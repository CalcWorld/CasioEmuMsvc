#define NOMINMAX
#include "../Server/Arguments.hpp"
#include "../Server/ServerControl.hpp"
#include <windows.h>
#include <shlobj.h>
#include <wrl.h>
#include <WebView2.h>
#include <algorithm>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

namespace {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
constexpr wchar_t windowClass[] = L"CasioEmu.WebView";
constexpr UINT readyMessage = WM_APP+1, stoppedMessage = WM_APP+2;

struct Text {
    LPWSTR value = nullptr;
    ~Text() { CoTaskMemFree(value); }
    std::wstring str() const { return value ? value : L""; }
};

int error(const std::wstring& message) {
    MessageBoxW(nullptr,message.c_str(),L"CasioEmu",MB_OK|MB_ICONERROR);
    return 1;
}

enum class WindowKind { Launcher, Emulator, Child };

struct Window {
    HWND hwnd{};
    HWND parent{};
    std::string instance;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    void resize() const {
        RECT rect{};
        if (controller && GetClientRect(hwnd,&rect)) controller->put_Bounds(rect);
    }
};

struct Desktop {
    casioemu::server::ServerControl server;
    ComPtr<ICoreWebView2Environment> environment;
    std::map<HWND,std::shared_ptr<Window>> windows;
    HWND launcher{};
    std::wstring origin;
    std::string selected;
    int result = 0;

    static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        if (msg==WM_NCCREATE) {
            auto create=reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto self=reinterpret_cast<Desktop*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
        auto it=self->windows.find(hwnd);
        if (it==self->windows.end()) return DefWindowProcW(hwnd,msg,wp,lp);
        auto w=it->second;
        switch (msg) {
        case WM_CLOSE:
            // Retain the launcher and its WindowProxy references while emulators are open.
            if (hwnd==self->launcher && std::any_of(self->windows.begin(),self->windows.end(),
                [](const auto& pair){ return !pair.second->instance.empty(); })) {
                ShowWindow(hwnd,SW_HIDE);
                return 0;
            }
            self->close(w);
            return 0;
        case WM_SIZE:
            if (w->controller) w->controller->put_IsVisible(wp!=SIZE_MINIMIZED);
            w->resize();
            break;
        case WM_MOVE:
            if (w->controller) w->controller->NotifyParentWindowPositionChanged();
            break;
        case WM_SETFOCUS:
            if (w->controller) w->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            break;
        case WM_DPICHANGED: {
            auto r=reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
            return 0;
        }
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }

    void close(std::shared_ptr<Window> w) {
        if (!windows.erase(w->hwnd)) return;
        std::vector<std::shared_ptr<Window>> children;
        for (auto& [hwnd,child]:windows)
            if (child->parent==w->hwnd) children.push_back(child);
        for (auto& child:children) close(child);
        if (!w->instance.empty() && std::none_of(windows.begin(),windows.end(),[&](const auto& pair) {
                return pair.second->instance==w->instance;
            })) {
            std::lock_guard lock(server.mutex);
            if (!server.stopping && server.closeInstance) server.closeInstance(w->instance);
        }
        if (w->controller) w->controller->Close();
        DestroyWindow(w->hwnd);
        if (launcher==w->hwnd) launcher=nullptr;
        if (windows.empty() || (windows.size()==1 && windows.contains(launcher) && !IsWindowVisible(launcher)))
            PostQuitMessage(0);
    }

    std::string instanceId(const std::wstring& url) const {
        const auto prefix=origin+L"/emu/#?id=";
        if (!url.starts_with(prefix)) return {};
        auto id=url.substr(prefix.size());
        id=id.substr(0,id.find(L'&'));
        if (id.empty() || id.find_first_not_of(L"0123456789")!=std::wstring::npos) return {};
        std::string result(id.size(),'0');
        std::transform(id.begin(),id.end(),result.begin(),[](wchar_t c){ return static_cast<char>(c); });
        return result;
    }

    bool activate(const std::wstring& url) {
        auto id=instanceId(url);
        if (url!=origin+L"/" && id.empty()) return false;
        for (auto& [handle,win]:windows) {
            if (id.empty() ? handle!=launcher : id!=win->instance) continue;
            ShowWindow(handle,IsIconic(handle)?SW_RESTORE:SW_SHOW);
            SetForegroundWindow(handle);
            return true;
        }
        return false;
    }

    HRESULT attach(const std::shared_ptr<Window>& w,ICoreWebView2Controller* controller) {
        w->controller=controller;
        if (FAILED(controller->get_CoreWebView2(&w->view))) return E_FAIL;
        w->resize();
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(w->view->get_Settings(&settings))) {
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
        }
        EventRegistrationToken token{};
        auto hwnd=w->hwnd;
        w->view->add_DocumentTitleChanged(Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
            [hwnd](ICoreWebView2* view,IUnknown*) -> HRESULT {
                Text text;
                if (SUCCEEDED(view->get_DocumentTitle(&text.value)) && text.value && *text.value)
                    SetWindowTextW(hwnd,text.value);
                return S_OK;
            }).Get(),&token);
        w->view->add_WindowCloseRequested(Callback<ICoreWebView2WindowCloseRequestedEventHandler>(
            [hwnd](ICoreWebView2*,IUnknown*) -> HRESULT {
                PostMessageW(hwnd,WM_CLOSE,0,0);
                return S_OK;
            }).Get(),&token);
        w->view->add_SourceChanged(Callback<ICoreWebView2SourceChangedEventHandler>(
            [this,hwnd](ICoreWebView2*,ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
                if (auto it=windows.find(hwnd);it!=windows.end()) {
                    Text source;
                    it->second->view->get_Source(&source.value);
                    auto url=source.str();
                    it->second->instance=instanceId(url);
                    if (url==origin+L"/") {
                        if (launcher && launcher!=hwnd) PostMessageW(hwnd,WM_CLOSE,0,0);
                        else launcher=hwnd;
                    } else if (launcher==hwnd) launcher=nullptr;
                }
                return S_OK;
            }).Get(),&token);
        return w->view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [this,hwnd](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                Text uri;
                args->get_Uri(&uri.value);
                auto url=uri.str();
                args->put_Handled(TRUE);
                if (activate(url)) return S_OK;
                ComPtr<ICoreWebView2Deferral> deferred;
                if (FAILED(args->GetDeferral(&deferred))) return E_FAIL;
                // An emulator outlives its launcher. Debugger and LCD follow their opener.
                auto kind=url.starts_with(origin+L"/emu/") ? WindowKind::Emulator :
                    url==origin+L"/" ? WindowKind::Launcher : WindowKind::Child;
                open(hwnd,kind,args,deferred);
                return S_OK;
            }).Get(),&token);
    }

    void open(HWND opener,WindowKind kind,ComPtr<ICoreWebView2NewWindowRequestedEventArgs> request={},
              ComPtr<ICoreWebView2Deferral> deferred={}) {
        UINT width=1180, height=820;
        if (!request && server.height>0 && server.width>0)
            width=MulDiv(height,server.width,server.height);
        UINT left=0,top=0;
        BOOL positioned=FALSE;
        ComPtr<ICoreWebView2WindowFeatures> features;
        if (request && SUCCEEDED(request->get_WindowFeatures(&features))) {
            BOOL sized=FALSE;
            features->get_HasSize(&sized);
            if (sized) {
                features->get_Width(&width);
                features->get_Height(&height);
            }
            features->get_HasPosition(&positioned);
            if (positioned) {
                features->get_Left(&left);
                features->get_Top(&top);
            }
        }
        auto w=std::make_shared<Window>();
        w->parent=kind==WindowKind::Child ? opener : nullptr;
        auto hwnd=w->hwnd=CreateWindowExW(0,windowClass,L"CasioEmu",WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,nullptr,nullptr,GetModuleHandleW(nullptr),this);
        if (!hwnd) {
            if (deferred) deferred->Complete();
            if (!request) PostQuitMessage(1);
            return;
        }
        windows[hwnd]=w;
        UINT dpi=GetDpiForWindow(hwnd);
        auto pixels=[dpi](UINT v){return MulDiv(static_cast<int>(v),dpi,96);};
        RECT rect{0,0,pixels(std::clamp(width,100u,16384u)),pixels(std::clamp(height,100u,16384u))};
        AdjustWindowRectExForDpi(&rect,WS_OVERLAPPEDWINDOW,FALSE,0,dpi);
        MONITORINFO monitor{sizeof(MONITORINFO)};
        GetMonitorInfoW(MonitorFromWindow(opener?opener:hwnd,MONITOR_DEFAULTTONEAREST),&monitor);
        auto work=monitor.rcWork;
        LONG cx=std::min(rect.right-rect.left,work.right-work.left);
        LONG cy=std::min(rect.bottom-rect.top,work.bottom-work.top);
        LONG x=positioned?pixels(left):work.left+(work.right-work.left-cx)/2;
        LONG y=positioned?pixels(top):work.top+(work.bottom-work.top-cy)/2;
        if (kind==WindowKind::Emulator) {
            x=work.left;
            y=work.top;
            // Use the first available column; a closed window leaves its slot free.
            for (;;) {
                LONG next=x;
                for (const auto& [handle,other]:windows) {
                    RECT r{};
                    if (other->instance.empty() || IsIconic(handle) || !GetWindowRect(handle,&r)) continue;
                    if (r.bottom>y && r.top<y+cy && r.left<x+cx && r.right>x)
                        next=std::max(next,r.right+pixels(8));
                }
                if (next==x || next+cx>work.right) break;
                x=next;
            }
        }
        SetWindowPos(hwnd,nullptr,std::clamp(x,work.left,work.right-cx),std::clamp(y,work.top,work.bottom-cy),
                     cx,cy,SWP_NOZORDER|SWP_NOACTIVATE);
        auto finish=[this,w,request,deferred](HRESULT status,ICoreWebView2Controller* controller) -> HRESULT {
            auto it=windows.find(w->hwnd);
            bool active=it!=windows.end() && it->second==w;
            if (!active || !controller) status=E_FAIL;
            if (SUCCEEDED(status)) status=attach(w,controller);
            if (SUCCEEDED(status)) {
                if (request) status=request->put_NewWindow(w->view.Get());
                else {
                    auto url=origin+L"/";
                    if (!selected.empty()) url+=L"emu/#?id="+std::wstring(selected.begin(),selected.end());
                    status=w->view->Navigate(url.c_str());
                }
            }
            if (deferred) deferred->Complete();
            if (!active) {
                if (controller) controller->Close();
            } else if (FAILED(status)) {
                if (!request) result=1;
                close(w);
                error(L"WebView2 window creation failed ("+std::to_wstring(status)+L").");
            } else {
                ShowWindow(w->hwnd,SW_SHOW);
                SetForegroundWindow(w->hwnd);
            }
            return S_OK;
        };
        auto hr=environment->CreateCoreWebView2Controller(hwnd,
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(finish).Get());
        if (FAILED(hr)) finish(hr,nullptr);
    }

    int run(std::map<std::string,std::string> args,const char* executable) {
        args["host"]="127.0.0.1";
        if (!args.contains("port")) args["port"]=std::to_string(casioemu::server::defaultPort);
#ifndef CASIOEMU_EMBED_FRONTEND
        if (!args.contains("webroot"))
            return error(L"This build needs webroot=<frontend directory> or imgui=1.");
#endif
        if (args.contains("webroot") && !fs::is_regular_file(fs::path(args.at("webroot"))/"index.html"))
            return error(L"Missing index.html in the specified webroot.");
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpfnWndProc=procedure;
        wc.lpszClassName=windowClass;
        wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(101));
        wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc)) return error(L"Cannot register the desktop window.");
        Text folder;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&folder.value)))
            return error(L"Cannot locate LocalAppData.");
        auto data=fs::path(folder.value)/"CasioEmu"/"WebView2";
        std::error_code ec;
        fs::create_directories(data,ec);
        if (ec) {
            data=fs::absolute(executable).parent_path()/"CasioEmu.WebView2";
            fs::create_directories(data);
        }
        MSG msg{};
        PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE);
        auto thread=GetCurrentThreadId();
        server.ready=[thread] {
            PostThreadMessageW(thread,readyMessage,0,0);
        };
        std::jthread service([&](std::stop_token stop) {
            std::stop_callback shutdown(stop,[this]{server.stopping=true;});
            int code=RunWebServer(args,executable,&server);
            PostThreadMessageW(thread,stoppedMessage,code,0);
        });
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            if (!msg.hwnd && msg.message==readyMessage) {
                // Synchronize with ready() before using the selected model.
                { std::lock_guard lock(server.mutex); selected=server.selected; }
                origin=L"http://127.0.0.1:"+std::to_wstring(std::stoul(args.at("port")));
                auto hr=CreateCoreWebView2EnvironmentWithOptions(nullptr,data.c_str(),nullptr,
                    Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                        [this](HRESULT status,ICoreWebView2Environment* env) -> HRESULT {
                            if (FAILED(status) || !env) PostQuitMessage(1);
                            else { environment=env; open(nullptr,selected.empty()?WindowKind::Launcher:WindowKind::Emulator); }
                            return S_OK;
                        }).Get());
                if (FAILED(hr)) { result=1; break; }
            } else if (!msg.hwnd && msg.message==stoppedMessage) {
                result=error(L"Cannot run the local service. Check the model directory and port "+
                    std::wstring(args.at("port").begin(),args.at("port").end())+L".");
                break;
            } else {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (msg.message==WM_QUIT && msg.wParam) result=1;
        server.stopping=true;
        while (!windows.empty()) close(windows.begin()->second);
        if (result && !environment && msg.message!=stoppedMessage)
            error(L"Cannot initialize WebView2. Please install Microsoft Edge WebView2 Runtime.");
        return result;
    }
};
}

int RunWindowsWebView(std::map<std::string,std::string> args,const char* executable) try {
    return Desktop{}.run(std::move(args),executable);
} catch (const std::exception& e) {
    MessageBoxA(nullptr,e.what(),"CasioEmu",MB_ICONERROR);
    return 1;
}
