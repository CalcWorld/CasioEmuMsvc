#define NOMINMAX
#include "../Server/Arguments.hpp"
#include "../Server/ServerControl.hpp"
#include "WindowManager.hpp"
#include <windows.h>
#include <shellapi.h>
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
constexpr UINT closeMessage = WM_APP+3, browserFailedMessage = WM_APP+4;

struct Text {
    LPWSTR value = nullptr;
    ~Text() { CoTaskMemFree(value); }
    std::wstring str() const { return value ? value : L""; }
};

int error(const std::wstring& message) {
    MessageBoxW(nullptr,message.c_str(),L"CasioEmu",MB_OK|MB_ICONERROR);
    return 1;
}

using namespace casioemu::desktop;

struct Window {
    HWND hwnd{};
    HWND parent{};
    WindowTarget target{WindowKind::Child};
    bool checkingClose=false;
    bool stopOnClose=false;
    ULONGLONG lastRecovery=0;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    void resize() const {
        RECT rect{};
        if (controller && GetClientRect(hwnd,&rect)) controller->put_Bounds(rect);
    }
};

struct Desktop : WindowManager<HWND,Window> {
    casioemu::server::ServerControl server;
    ComPtr<ICoreWebView2Environment> environment;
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
            if (w->target.kind==WindowKind::Launcher && w->view) {
                if (w->checkingClose) return 0;
                w->checkingClose=true;
                auto check=Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                    [weak=std::weak_ptr(w)](HRESULT status,LPCWSTR value) -> HRESULT {
                        if (auto win=weak.lock()) {
                            win->checkingClose=false;
                            if (FAILED(status) || !value || std::wstring_view(value)!=L"false")
                                PostMessageW(win->hwnd,closeMessage,0,0);
                        }
                        return S_OK;
                    });
                if (SUCCEEDED(w->view->ExecuteScript(
                    L"window.dispatchEvent(new Event('emu-before-close',{cancelable:true}))",check.Get()))) return 0;
                w->checkingClose=false;
            }
            [[fallthrough]];
        case closeMessage:
            if (w->target.kind==WindowKind::Launcher && self->hasEmulator())
                ShowWindow(hwnd,SW_HIDE);
            else self->close(w,true);
            return 0;
        case browserFailedMessage:
            if (!self->result) {
                self->result=1;
                error(L"WebView2 stopped unexpectedly. Please restart CasioEmu.");
                PostQuitMessage(1);
            }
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

    void close(std::shared_ptr<Window> w,bool requested=false) {
        if (!windows.erase(w->hwnd)) return;
        if (w->target.kind==WindowKind::Emulator) {
            if (!requested || w->stopOnClose) stopInstance(w->target);
            else if (!hasEmulator() && !server.stopping) {
                // Keep the desktop service reachable even after a direct model launch.
                auto home=findTarget({WindowKind::Launcher});
                if (!home) open(nullptr,{WindowKind::Launcher});
                else if (!IsWindowVisible(home->hwnd)) activate(home->hwnd);
            }
        }
        for (auto& child:childrenOf(w->hwnd)) close(child);
        if (w->controller) w->controller->Close();
        DestroyWindow(w->hwnd);
        auto launcher=findTarget({WindowKind::Launcher});
        if (windows.empty() || (windows.size()==1 && launcher && launcher->view && !IsWindowVisible(launcher->hwnd)))
            PostQuitMessage(0);
    }

    void stopInstance(const WindowTarget& target) {
        std::lock_guard lock(server.mutex);
        if (!server.stopping && server.closeInstance) server.closeInstance(target.instance);
    }

    static void activate(HWND handle) {
        ShowWindow(handle,IsIconic(handle)?SW_RESTORE:SW_SHOW);
        SetForegroundWindow(handle);
    }

    bool local(const std::wstring& url) const { return url.starts_with(origin+L"/"); }

    static void external(HWND hwnd,const std::wstring& url) {
        if (url.starts_with(L"https://") || url.starts_with(L"http://"))
            ShellExecuteW(hwnd,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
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
        w->view->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
            [weak=std::weak_ptr(w)](ICoreWebView2* view,ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                auto win=weak.lock();
                if (!win) return S_OK;
                COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                if (FAILED(args->get_ProcessFailedKind(&kind))) return S_OK;
                if (kind==COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
                    auto now=GetTickCount64();
                    if (win->target.kind!=WindowKind::Child && (!win->lastRecovery || now-win->lastRecovery>10000)) {
                        win->lastRecovery=now;
                        if (SUCCEEDED(view->Reload())) return S_OK;
                    }
                    PostMessageW(win->hwnd,WM_CLOSE,0,0);
                } else if (kind==COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED)
                    PostMessageW(win->hwnd,browserFailedMessage,0,0);
                return S_OK;
            }).Get(),&token);
        w->view->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [weak=std::weak_ptr(w)](ICoreWebView2*,ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                auto win=weak.lock();
                Text command;
                if (!win || FAILED(args->TryGetWebMessageAsString(&command.value))) return S_OK;
                auto message=command.str();
                if (message==L"emu-activate") activate(win->hwnd);
                else if (message==L"emu-stop-on-close") win->stopOnClose=true;
                else if (message==L"emu-keep-on-close") win->stopOnClose=false;
                return S_OK;
            }).Get(),&token);
        w->view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
            [this,hwnd,child=w->target.kind==WindowKind::Child](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                Text uri;
                args->get_Uri(&uri.value);
                auto url=uri.str();
                // The login popup navigates from about:blank to the provider and back.
                if (child && url==origin+L"/") {
                    args->put_Cancel(TRUE);
                    PostMessageW(hwnd,WM_CLOSE,0,0);
                } else if (!child && !local(url) && url!=L"about:blank" && !url.starts_with(L"blob:"+origin+L"/")) {
                    args->put_Cancel(TRUE);
                    BOOL user=FALSE;
                    if (SUCCEEDED(args->get_IsUserInitiated(&user)) && user) external(hwnd,url);
                }
                return S_OK;
            }).Get(),&token);
        return w->view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [this,hwnd](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                Text uri;
                args->get_Uri(&uri.value);
                auto url=uri.str();
                args->put_Handled(TRUE);
                if (!local(url) && url!=L"about:blank" && !url.empty()) {
                    BOOL user=FALSE;
                    if (SUCCEEDED(args->get_IsUserInitiated(&user)) && user) external(hwnd,url);
                    return S_OK;
                }
                auto target=local(url) ? WindowTarget::local(std::wstring_view(url).substr(origin.size()))
                                       : WindowTarget{WindowKind::Child};
                if (auto existing=findTarget(target)) {
                    activate(existing->hwnd);
                    return S_OK;
                }
                ComPtr<ICoreWebView2Deferral> deferred;
                if (FAILED(args->GetDeferral(&deferred))) {
                    if (target.kind==WindowKind::Emulator) stopInstance(target);
                    return E_FAIL;
                }
                open(hwnd,target,args,deferred);
                return S_OK;
            }).Get(),&token);
    }

    void open(HWND opener,WindowTarget target,ComPtr<ICoreWebView2NewWindowRequestedEventArgs> request={},
              ComPtr<ICoreWebView2Deferral> deferred={}) {
        UINT width=1180, height=820;
        if (!request && target.kind==WindowKind::Emulator && server.height>0 && server.width>0) {
            width=server.width;
            height=server.height;
        }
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
        w->target=target;
        w->parent=target.followsOpener()?opener:nullptr;
        auto hwnd=w->hwnd=CreateWindowExW(0,windowClass,L"CasioEmu",WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,nullptr,nullptr,GetModuleHandleW(nullptr),this);
        if (!hwnd) {
            if (target.kind==WindowKind::Emulator) stopInstance(target);
            if (deferred) deferred->Complete();
            if (!request) PostQuitMessage(1);
            return;
        }
        windows[hwnd]=w;
        UINT dpi=GetDpiForWindow(hwnd);
        auto pixels=[dpi](UINT v){return MulDiv(static_cast<int>(v),dpi,96);};
        RECT frame{};
        AdjustWindowRectExForDpi(&frame,WS_OVERLAPPEDWINDOW,FALSE,0,dpi);
        const LONG borderX=frame.right-frame.left, borderY=frame.bottom-frame.top;
        MONITORINFO monitor{sizeof(MONITORINFO)};
        GetMonitorInfoW(MonitorFromWindow(opener?opener:hwnd,MONITOR_DEFAULTTONEAREST),&monitor);
        auto work=monitor.rcWork;
        LONG cx=std::min(borderX+pixels(std::clamp(width,100u,16384u)),work.right-work.left);
        LONG cy=std::min(borderY+pixels(std::clamp(height,100u,16384u)),work.bottom-work.top);
        LONG x=positioned?pixels(left):work.left+(work.right-work.left-cx)/2;
        LONG y=positioned?pixels(top):work.top+(work.bottom-work.top-cy)/2;
        if (target.kind==WindowKind::Emulator) {
            // Fill the work area vertically. Only the panel aspect ratio matters here.
            cy=work.bottom-work.top;
            if (width && height && cy>borderY)
                cx=std::min(borderX+MulDiv(cy-borderY,width,height),work.right-work.left);
            x=work.left;
            y=work.top;
            // Use the first available column; a closed window leaves its slot free.
            for (;;) {
                LONG next=x;
                for (const auto& [handle,other]:windows) {
                    RECT r{};
                    if (handle==hwnd || other->target.kind!=WindowKind::Emulator || IsIconic(handle) || !GetWindowRect(handle,&r)) continue;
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
                    if (w->target.kind==WindowKind::Emulator) url+=L"emu/#?id="+std::wstring(w->target.instance.begin(),w->target.instance.end());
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
                activate(w->hwnd);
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
                            else { environment=env; open(nullptr,{selected.empty()?WindowKind::Launcher:WindowKind::Emulator,selected}); }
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
