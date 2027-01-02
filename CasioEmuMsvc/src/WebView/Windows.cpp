#include "Platform/Log.hpp"
#define NOMINMAX
#include "../Server/Arguments.hpp"
#include "Bridge.hpp"
#include "WindowManager.hpp"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <wrl.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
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
constexpr UINT taskMessage = WM_APP+1;
constexpr std::wstring_view appOrigin=L"https://casioemu.invalid";
constexpr UINT closeMessage = WM_APP+3, browserFailedMessage = WM_APP+4, rendererFailedMessage = WM_APP+5;

struct Text {
    LPWSTR value = nullptr;
    ~Text() { CoTaskMemFree(value); }
    std::wstring str() const { return value ? value : L""; }
};

int error(const std::wstring& message) {
    casioemu::logger::Error("WebView","Windows WebView startup or window creation failed");
    MessageBoxW(nullptr,message.c_str(),L"CasioEmu",MB_OK|MB_ICONERROR);
    return 1;
}

int environmentError(HRESULT status) {
    Text version;
    const auto available=GetAvailableCoreWebView2BrowserVersionString(nullptr,&version.value);
    casioemu::logger::Error("WebView","WebView2 environment initialization failed (HRESULT 0x%08lX; runtime probe 0x%08lX)",
        static_cast<unsigned long>(status),static_cast<unsigned long>(available));
    // Only offer installation when both the failure and the SDK runtime probe
    // indicate absence. A present runtime can fail for unrelated reasons.
    const auto missing=HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    if (available==missing && (status==missing || status==HRESULT_FROM_WIN32(ERROR_PRODUCT_UNINSTALLED))) {
        constexpr wchar_t bootstrapper[]=L"https://go.microsoft.com/fwlink/p/?LinkId=2124703";
        if (MessageBoxW(nullptr,L"Microsoft Edge WebView2 Runtime was not found.\n\n"
            L"Open Microsoft's official Evergreen Runtime download? Install it, then restart CasioEmu.",
            L"CasioEmu",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES) {
            if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",bootstrapper,nullptr,nullptr,SW_SHOWNORMAL))<=32)
                MessageBoxW(nullptr,(std::wstring(L"Cannot open the browser. Download the runtime from:\n")+bootstrapper).c_str(),
                    L"CasioEmu",MB_OK|MB_ICONERROR);
        }
        return 1;
    }
    return error(L"Cannot initialize WebView2 (HRESULT "+std::to_wstring(status)+L"). Restart CasioEmu. If the problem persists, check the diagnostic log.");
}

using namespace casioemu::desktop;

const char* windowKind(WindowKind kind) {
    switch (kind) {
    case WindowKind::Launcher: return "launcher";
    case WindowKind::Emulator: return "emulator";
    case WindowKind::Debugger: return "debugger";
    case WindowKind::Child: return "child";
    }
    return "unknown";
}

std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    const auto size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),int(value.size()),nullptr,0,nullptr,nullptr);
    if (!size) return {};
    std::string out(size,'\0');
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),int(value.size()),out.data(),size,nullptr,nullptr);
    return out;
}
std::wstring wide(std::string_view value) {
    if (value.empty()) return {};
    const auto size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),int(value.size()),nullptr,0);
    if (!size) return {};
    std::wstring out(size,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),int(value.size()),out.data(),size);
    return out;
}

void chooseNativeFile(HWND owner,PickerMode mode,const std::string& name,NativeFileChosen chosen) {
    const bool save=mode==PickerMode::Save;
    const bool folder=mode==PickerMode::ModelFolder;
    ComPtr<IFileDialog> dialog;
    const auto& cls=save?CLSID_FileSaveDialog:CLSID_FileOpenDialog;
    if(FAILED(CoCreateInstance(cls,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(dialog.GetAddressOf())))){
        chosen({{},true});return;
    }
    DWORD options=0;
    if(FAILED(dialog->GetOptions(&options))||
       FAILED(dialog->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|
            (folder?FOS_PICKFOLDERS:save?FOS_OVERWRITEPROMPT:FOS_FILEMUSTEXIST)))){
        chosen({{},true});return;
    }
    const bool textFile=save&&name.ends_with(".txt");
    const wchar_t* pattern=textFile?L"*.txt":L"*.package";
    const COMDLG_FILTERSPEC filter[]={{pattern,pattern}};
    if(!folder && mode!=PickerMode::Text)dialog->SetFileTypes(1,filter);
    if(save){dialog->SetDefaultExtension(textFile?L"txt":L"package");dialog->SetFileName(wide(name).c_str());}
    const auto hr=dialog->Show(owner);
    if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)){chosen({});return;}
    if(FAILED(hr)){chosen({{},true});return;}
    ComPtr<IShellItem> item;Text selected;
    if(FAILED(dialog->GetResult(item.GetAddressOf()))||
       FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&selected.value))||!selected.value){
        chosen({{},true});return;
    }
    chosen({selectedPath(fs::path(selected.value),mode)});
}

struct UiTasks {
    HWND receiver=nullptr;
    std::mutex mutex;
    std::deque<Task> tasks;
    bool closed=false;
    void schedule(Task task) {
        std::lock_guard lock(mutex);
        if (closed) return;
        // A window message also reaches us in nested modal loops.
        if (tasks.empty() && !PostMessageW(receiver,taskMessage,0,0))
            SetTimer(receiver,1,10,nullptr);
        tasks.push_back(std::move(task));
    }
    void dispatch() {
        std::deque<Task> queue;
        { std::lock_guard lock(mutex);queue.swap(tasks); }
        for (auto& task:queue) task();
    }
};

struct Window : WindowState {
    HWND hwnd{};
    HWND parent{};
    bool checkingClose=false;
    bool minimized=false;
    // The first app navigation of an adopted popup can miss interception.
    // Retain the original URL (including its private fragment) until the
    // browser's pending navigation is cancelled and popup setup is complete.
    std::wstring popupUrl;
    bool popupCancelled=false;
    bool popupReady=false;
    const char* navigationRoute="unknown";
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    std::shared_ptr<Bridge> bridge;
    void resize() const {
        RECT rect{};
        if (controller && GetClientRect(hwnd,&rect)) controller->put_Bounds(rect);
    }
};

struct Desktop : WindowManager<HWND,Window> {
    std::shared_ptr<UiTasks> tasks=std::make_shared<UiTasks>();
    std::unique_ptr<Backend> backend;
    casioemu::server::Selection selected;
    ComPtr<ICoreWebView2Environment> environment;
    const std::wstring origin{appOrigin};
    int result = 0;
    HRESULT environmentStatus=E_FAIL;

    static LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        if (msg==WM_NCCREATE) {
            auto create=reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto self=reinterpret_cast<Desktop*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
        if (hwnd==self->tasks->receiver && (msg==taskMessage || (msg==WM_TIMER && wp==1))) {
            if (msg==WM_TIMER) KillTimer(hwnd,1);
            self->tasks->dispatch();
            return 0;
        }
        auto it=self->windows.find(hwnd);
        if (it==self->windows.end()) return DefWindowProcW(hwnd,msg,wp,lp);
        auto w=it->second;
        switch (msg) {
        case WM_CLOSE:
            if ((w->target.kind==WindowKind::Launcher || w->target.kind==WindowKind::Emulator) && w->view) {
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
            if (w->quitsOnRequestedClose()) {
                self->backend->cancelAuthorization();
                PostQuitMessage(0); // Existing shutdown closes every view and stops all workers.
            }
            else self->close(w,CloseReason::Requested);
            return 0;
        case rendererFailedMessage:
            self->close(w,CloseReason::Failure);
            return 0;
        case browserFailedMessage:
            if (!self->result) {
                self->result=1;
                error(L"WebView2 stopped unexpectedly. Please restart CasioEmu.");
                PostQuitMessage(1);
            }
            return 0;
        case WM_SIZE:
            // A controller created while the HWND is hidden needs the first
            // non-minimized notification too, even when the state did not change.
            if (w->controller) w->controller->put_IsVisible(wp!=SIZE_MINIMIZED);
            if (w->controller && w->minimized!=(wp==SIZE_MINIMIZED)) {
                w->minimized=wp==SIZE_MINIMIZED;
                // Older runtimes still support hiding the controller without a memory hint.
                ComPtr<ICoreWebView2_19> memory;
                if (w->view && SUCCEEDED(w->view.As(&memory)))
                    memory->put_MemoryUsageTargetLevel(w->minimized ?
                        COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
            }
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

    void close(std::shared_ptr<Window> w,CloseReason reason) {
        if (!windows.erase(w->hwnd)) return;
        const auto action=afterClose(*w,reason);
        if (action==CloseAction::StopInstance) backend->stop(w->target.instance);
        else if (action==CloseAction::ShowLauncher) {
            auto home=findTarget({WindowKind::Launcher});
            if (!home) open(nullptr,{WindowKind::Launcher});
            else if (!IsWindowVisible(home->hwnd)) activate(home->hwnd);
        }
        if (w->target.kind==WindowKind::Launcher && backend) backend->cancelAuthorization();
        for (auto& child:childrenOf(w->hwnd)) close(child,reason);
        if (w->bridge) w->bridge->close();
        if (w->controller) w->controller->Close();
        DestroyWindow(w->hwnd);
        auto launcher=findTarget({WindowKind::Launcher});
        if (windows.empty() || (windows.size()==1 && launcher && launcher->view && !IsWindowVisible(launcher->hwnd)))
            PostQuitMessage(0);
    }

    static void activate(HWND handle) {
        ShowWindow(handle,IsIconic(handle)?SW_RESTORE:SW_SHOW);
        SetForegroundWindow(handle);
    }

    bool local(std::wstring_view url) const {
        return url.size()>origin.size() && url.starts_with(origin) && url[origin.size()]==L'/';
    }
    bool application(std::wstring_view url) const {
        if (!local(url)) return false;
        return applicationPath(utf8(url.substr(origin.size())));
    }
    const char* route(std::wstring_view url) const {
        if (url==L"about:blank") return "about:blank";
        if (!local(url)) return "other";
        auto path=url.substr(origin.size());
        path=path.substr(0,path.find_first_of(L"?#"));
        if (path==L"/" || path==L"/index.html") return "/";
        if (path==L"/emu" || path==L"/emu/") return "/emu/";
        if (path==L"/debugger" || path==L"/debugger/") return "/debugger/";
        return "local resource";
    }

    bool active(const std::shared_ptr<Window>& w) const {
        auto it=windows.find(w->hwnd);
        return it!=windows.end() && it->second==w;
    }

    void failPopupNavigation(const std::shared_ptr<Window>& w,HRESULT status) {
        casioemu::logger::Error("WebView","WebView2 popup navigation failed (%s, %s, HRESULT 0x%08lX)",
            windowKind(w->target.kind),w->navigationRoute,static_cast<unsigned long>(status));
        close(w,CloseReason::Failure);
        error(L"WebView2 window navigation failed ("+std::to_wstring(status)+L").");
    }

    void navigatePopup(const std::shared_ptr<Window>& w) {
        if (!w->popupReady || !w->popupCancelled || w->popupUrl.empty()) return;
        // Defer until the current WebView2 callback has returned. In particular,
        // never Navigate while put_NewWindow or its deferral is still pending.
        auto url=std::exchange(w->popupUrl,{});
        tasks->schedule([this,weak=std::weak_ptr(w),url=std::move(url)] {
            auto win=weak.lock();
            if (!win || !active(win)) return;
            casioemu::logger::Info("WebView","WebView2 starting local popup navigation (%s, %s)",
                windowKind(win->target.kind),route(url));
            auto status=win->view->Navigate(url.c_str());
            if (FAILED(status)) failPopupNavigation(win,status);
        });
    }

    static bool external(HWND hwnd,const std::wstring& url) {
        if (url.starts_with(L"https://") || url.starts_with(L"http://"))
            return reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
        return false;
    }

    std::shared_ptr<Bridge> bridge(const std::shared_ptr<Window>& w) {
        return std::make_shared<Bridge>(*backend,[ui=tasks](Task task){ui->schedule(std::move(task));},
            [weak=std::weak_ptr(w)](std::string value) {
                if (auto win=weak.lock();win && win->view) win->view->PostWebMessageAsJson(wide(value).c_str());
            }, [hwnd=w->hwnd](const std::string& url) { return external(hwnd,wide(url)); },
            [this,weak=std::weak_ptr(w)](unsigned id,size_t size)->std::shared_ptr<unsigned char> {
                auto win=weak.lock();
                ComPtr<ICoreWebView2Environment12> env;
                ComPtr<ICoreWebView2_17> view;
                ComPtr<ICoreWebView2SharedBuffer> buffer;
                BYTE* data=nullptr;
                if (!win || FAILED(environment.As(&env)) || FAILED(win->view.As(&view)) ||
                    FAILED(env->CreateSharedBuffer(size,&buffer)) || FAILED(buffer->get_Buffer(&data)) ||
                    FAILED(view->PostSharedBufferToScript(buffer.Get(),COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY,
                                                          std::to_wstring(id).c_str()))) return {};
                return {data,[buffer](BYTE*){buffer->Close();}};
            },[weak=std::weak_ptr(w)](PickerMode mode,std::string name,NativeFileChosen chosen){
                auto win=weak.lock();
                if(!win||!win->hwnd||!IsWindow(win->hwnd)){chosen({});return;}
                chooseNativeFile(win->hwnd,mode,name,std::move(chosen));
            });
    }

    HRESULT attach(const std::shared_ptr<Window>& w,ICoreWebView2Controller* controller) {
        w->controller=controller;
        const auto viewStatus=controller->get_CoreWebView2(&w->view);
        if (FAILED(viewStatus)) return viewStatus;
        if (!w->view) return E_FAIL;
        w->resize();
        w->bridge=bridge(w);
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(w->view->get_Settings(&settings))) {
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
            settings->put_AreDevToolsEnabled(enableWebInspector);
            // WebView2 groups F12 with reload, print and save. Editing shortcuts
            // and page key events remain available when accelerators are off.
            ComPtr<ICoreWebView2Settings3> shortcuts;
            if (SUCCEEDED(settings.As(&shortcuts)))
                shortcuts->put_AreBrowserAcceleratorKeysEnabled(enableWebInspector);
            ComPtr<ICoreWebView2Settings5> gestures;
            if (SUCCEEDED(settings.As(&gestures))) gestures->put_IsPinchZoomEnabled(FALSE);
        }
        EventRegistrationToken token{};
        auto hwnd=w->hwnd;
        w->view->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [this,hwnd](ICoreWebView2* view,ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                COREWEBVIEW2_PERMISSION_KIND kind{};
                if (FAILED(args->get_PermissionKind(&kind)) || kind!=COREWEBVIEW2_PERMISSION_KIND_CLIPBOARD_READ)
                    return S_OK;
                Text uri,source;
                BOOL gesture=FALSE;
                const bool allow=GetForegroundWindow()==hwnd &&
                    SUCCEEDED(args->get_IsUserInitiated(&gesture)) && gesture &&
                    SUCCEEDED(args->get_Uri(&uri.value)) && (uri.str()==origin || local(uri.str())) &&
                    SUCCEEDED(view->get_Source(&source.value)) && application(source.str());
                ComPtr<ICoreWebView2PermissionRequestedEventArgs3> request;
                if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&request))))
                    request->put_SavesInProfile(FALSE);
                return args->put_State(allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);
            }).Get(),&token);
        ComPtr<ICoreWebView2_11> menus;
        if (SUCCEEDED(w->view.As(&menus))) {
            menus->add_ContextMenuRequested(Callback<ICoreWebView2ContextMenuRequestedEventHandler>(
                [](ICoreWebView2*,ICoreWebView2ContextMenuRequestedEventArgs* args) -> HRESULT {
                    ComPtr<ICoreWebView2ContextMenuTarget> target;
                    BOOL editable=FALSE;
                    if (SUCCEEDED(args->get_ContextMenuTarget(&target)) && target)
                        target->get_IsEditable(&editable);
                    ComPtr<ICoreWebView2ContextMenuItemCollection> items;
                    UINT32 count=0;
                    if (!editable || FAILED(args->get_MenuItems(&items)) || !items ||
                        FAILED(items->get_Count(&count))) return args->put_Handled(TRUE);
                    // Names are invariant across WebView2 UI languages.
                    bool kept=false;
                    while (count) {
                        ComPtr<ICoreWebView2ContextMenuItem> item;
                        Text name;
                        --count;
                        if (SUCCEEDED(items->GetValueAtIndex(count,&item)) && item &&
                            SUCCEEDED(item->get_Name(&name.value))) {
                            auto key=name.str();
                            if (key==L"undo" || key==L"redo" || key==L"cut" || key==L"copy" ||
                                key==L"paste" || key==L"delete" || key==L"selectAll") {
                                kept=true;
                                continue;
                            }
                        }
                        if (FAILED(items->RemoveValueAtIndex(count))) return args->put_Handled(TRUE);
                    }
                    return args->put_Handled(!kept);
                }).Get(),&token);
        } else if (settings) settings->put_AreDefaultContextMenusEnabled(FALSE);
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
        auto status=w->view->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [weak=std::weak_ptr(w)](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                auto win=weak.lock();
                BOOL ok=FALSE;
                COREWEBVIEW2_WEB_ERROR_STATUS code{};
                if (win && SUCCEEDED(args->get_IsSuccess(&ok)) && !ok && SUCCEEDED(args->get_WebErrorStatus(&code))
                    && code!=COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
                    UINT64 navigationId=0;
                    args->get_NavigationId(&navigationId);
                    casioemu::logger::Warn("WebView","WebView2 navigation failed (%s, %s, navigation %llu, WebErrorStatus %d)",
                        windowKind(win->target.kind),win->navigationRoute,static_cast<unsigned long long>(navigationId),int(code));
                }
                return S_OK;
            }).Get(),&token);
        if (FAILED(status)) return status;
        w->view->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
            [weak=std::weak_ptr(w)](ICoreWebView2* view,ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                auto win=weak.lock();
                if (!win) return S_OK;
                COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                if (FAILED(args->get_ProcessFailedKind(&kind))) return S_OK;
                casioemu::logger::Error("WebView","WebView2 process failure (kind %d)",int(kind));
                if (kind==COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
                    if (win->retryRenderer() && SUCCEEDED(view->Reload())) {
                        casioemu::logger::Info("WebView","Renderer recovery requested");
                        return S_OK;
                    }
                    PostMessageW(win->hwnd,rendererFailedMessage,0,0);
                } else if (kind==COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED)
                    PostMessageW(win->hwnd,browserFailedMessage,0,0);
                return S_OK;
            }).Get(),&token);
        status=w->view->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [this,weak=std::weak_ptr(w)](ICoreWebView2*,ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                auto win=weak.lock();
                Text command,source;
                if (!win || FAILED(args->get_Source(&source.value)) ||
                    FAILED(args->TryGetWebMessageAsString(&command.value))) return S_OK;
                const auto url=source.str(), message=command.str();
                if (message==L"emu-activate" && (application(url) ||
                    (win->target.kind==WindowKind::Child && url==L"about:blank"))) activate(win->hwnd);
                else if (application(url)) {
                    auto cmd=utf8(message);
                    if (cmd=="emu-close" && (win->target.kind==WindowKind::Emulator || win->target.kind==WindowKind::Launcher))
                        PostMessageW(win->hwnd,closeMessage,0,0);
                    else if (!win->setClosePreference(cmd)) win->bridge->message(cmd);
                }
                return S_OK;
            }).Get(),&token);
        if (FAILED(status)) return status;
        status=w->view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
            [this,weak=std::weak_ptr(w),hwnd](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                auto win=weak.lock();
                if (!win) return S_OK;
                Text uri;
                if (FAILED(args->get_Uri(&uri.value))) return E_FAIL;
                auto url=uri.str();
                win->navigationRoute=route(url);
                if (!application(url) && url!=L"about:blank" && !url.starts_with(L"blob:"+origin+L"/")) {
                    args->put_Cancel(TRUE);
                    BOOL user=FALSE;
                    if (SUCCEEDED(args->get_IsUserInitiated(&user)) && user) external(hwnd,url);
                } else if (application(url)) {
                    // put_NewWindow replaces the underlying contents and the
                    // pending first document can bypass WebResourceRequested,
                    // even if registration follows the documented order.
                    // Cancel only that initial app navigation, then explicitly
                    // Navigate the same adopted view once interception is ready.
                    if (!win->popupUrl.empty() && !win->popupCancelled) {
                        // Some runtimes may report a navigation URI without
                        // its fragment. Always preserve the original attempt/id.
                        auto initial=std::wstring_view(win->popupUrl);
                        if (url==initial || url==initial.substr(0,initial.find(L'#'))) {
                            const auto cancel=args->put_Cancel(TRUE);
                            if (FAILED(cancel)) {
                                win->popupUrl.clear();
                                tasks->schedule([this,weak,cancel] {
                                    if (auto current=weak.lock();current && active(current))
                                        failPopupNavigation(current,cancel);
                                });
                                return cancel;
                            }
                            win->popupCancelled=true;
                            navigatePopup(win);
                            return S_OK;
                        }
                        win->popupUrl.clear(); // A different navigation superseded the request.
                    }
                    if (win->bridge) win->bridge->close();
                    win->bridge=bridge(win);
                }
                return S_OK;
            }).Get(),&token);
        if (FAILED(status)) return status;
        return w->view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [this,hwnd](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                Text uri;
                args->get_Uri(&uri.value);
                auto url=uri.str();
                args->put_Handled(TRUE);
                if (!application(url) && url!=L"about:blank" && !url.empty()) {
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
                // The launcher has no opener contract. Use the same local navigation
                // as startup, after the resource handler is attached, rather than
                // adopting WebView2's pending target=_blank navigation.
                if (target.kind==WindowKind::Launcher && url==origin+L"/") {
                    open(nullptr,target);
                    return S_OK;
                }
                ComPtr<ICoreWebView2Deferral> deferred;
                if (FAILED(args->GetDeferral(&deferred))) {
                    return E_FAIL;
                }
                open(hwnd,target,args,deferred,application(url)?std::move(url):std::wstring{});
                return S_OK;
            }).Get(),&token);
    }

    HRESULT attachResources(const std::shared_ptr<Window>& w) {
        EventRegistrationToken token{};
        auto status=w->view->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [this,weak=std::weak_ptr(w)](ICoreWebView2*,ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                auto win=weak.lock();
                ComPtr<ICoreWebView2WebResourceRequest> resource;
                Text url,method;
                if (!win || FAILED(args->get_Request(&resource)) || FAILED(resource->get_Uri(&url.value)) ||
                    FAILED(resource->get_Method(&method.value)) || !local(url.str())) return S_OK;
                ComPtr<ICoreWebView2Deferral> deferral;
                if (FAILED(args->GetDeferral(&deferral))) return E_FAIL;
                ComPtr<ICoreWebView2WebResourceRequestedEventArgs> request(args);
                COREWEBVIEW2_WEB_RESOURCE_CONTEXT context{};
                const bool document=SUCCEEDED(args->get_ResourceContext(&context)) &&
                    context==COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT;
                auto send=[env=environment,request,deferral,head=method.str()==L"HEAD",document,
                    kind=windowKind(win->target.kind),path=route(url.str())](casioemu::net::Response res) {
                    ComPtr<IStream> stream;
                    if (!head && !res.body.empty() && res.body.size()<=UINT_MAX)
                        stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(res.body.data()),UINT(res.body.size())));
                    std::wstring headers;
                    for (const auto& [key,value]:res.headers)
                        headers+=wide(key)+L": "+wide(value)+L"\r\n";
                    ComPtr<ICoreWebView2WebResourceResponse> reply;
                    auto status=env->CreateWebResourceResponse(stream.Get(),res.status,res.status==200?L"OK":L"Local resource",
                        headers.c_str(),&reply);
                    if (SUCCEEDED(status)) status=request->put_Response(reply.Get());
                    if (FAILED(status))
                        casioemu::logger::Error("WebView","WebView2 local response failed (%s, %s, HRESULT 0x%08lX)",
                            kind,path,static_cast<unsigned long>(status));
                    else if (document)
                        casioemu::logger::Info("WebView","WebView2 local document served (%s, %s, status %d)",kind,path,res.status);
                    const auto complete=deferral->Complete();
                    if (FAILED(complete))
                        casioemu::logger::Warn("WebView","WebView2 resource deferral failed (HRESULT 0x%08lX)",
                            static_cast<unsigned long>(complete));
                };
                if (method.str()==L"GET" || method.str()==L"HEAD")
                    win->bridge->resource(utf8(std::wstring_view(url.str()).substr(origin.size())),std::move(send));
                else { casioemu::net::Response res;res.status=405;send(std::move(res)); }
                return S_OK;
            }).Get(),&token);
        if (FAILED(status)) return status;
        const auto filter=(origin+L"/*");
        ComPtr<ICoreWebView2_22> sourceKinds;
        const auto queried=w->view.As(&sourceKinds);
        if (SUCCEEDED(queried))
            status=sourceKinds->AddWebResourceRequestedFilterWithRequestSourceKinds(filter.c_str(),
                COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL,COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_DOCUMENT);
        else if (queried==E_NOINTERFACE)
            status=w->view->AddWebResourceRequestedFilter(filter.c_str(),COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        else status=queried;
        if (SUCCEEDED(status))
            casioemu::logger::Info("WebView","WebView2 resource interception ready (%s, %s filter)",
                windowKind(w->target.kind),SUCCEEDED(queried)?"document source":"legacy");
        return status;
    }

    void open(HWND opener,WindowTarget target,ComPtr<ICoreWebView2NewWindowRequestedEventArgs> request={},
              ComPtr<ICoreWebView2Deferral> deferred={},std::wstring popupUrl={}) {
        UINT width=1180, height=820;
        if (!request && target.kind==WindowKind::Emulator && selected.height>0 && selected.width>0) {
            width=selected.width;
            height=selected.height;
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
        w->popupUrl=std::move(popupUrl);
        w->parent=target.followsOpener()?opener:nullptr;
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
        // Browser popup sizes reserve toolbar space. Fill the work area for
        // side-by-side native windows, keeping stacked debugger placement.
        RECT owner{};
        const bool stacked=target.kind==WindowKind::Debugger && positioned && opener &&
            GetWindowRect(opener,&owner) && (y>=owner.bottom || y+cy<=owner.top);
        if (target.kind==WindowKind::Emulator || (target.kind==WindowKind::Debugger && !stacked)) {
            y=work.top;
            cy=work.bottom-work.top;
        }
        if (target.kind==WindowKind::Emulator) {
            if (width && height && cy>borderY)
                cx=std::min(borderX+MulDiv(cy-borderY,width,height),work.right-work.left);
            x=work.left;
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
            const bool alive=active(w);
            const char* stage="controller";
            if ((!alive || !controller) && SUCCEEDED(status)) status=E_FAIL;
            if (SUCCEEDED(status)) {
                stage="event handlers";
                status=attach(w,controller);
            }
            if (SUCCEEDED(status) && request) {
                stage="adopt popup";
                status=request->put_NewWindow(w->view.Get());
            }
            if (SUCCEEDED(status)) {
                // Microsoft requires WebResourceRequested registration on the
                // new web contents AFTER put_NewWindow (unlike settings).
                stage="resource interception";
                status=attachResources(w);
            }
            if (SUCCEEDED(status) && !request) {
                stage="navigate";
                auto url=origin+L"/";
                if (w->target.kind==WindowKind::Emulator) url+=L"emu/#?id="+std::wstring(w->target.instance.begin(),w->target.instance.end());
                status=w->view->Navigate(url.c_str());
            }
            if (deferred) {
                const auto complete=deferred->Complete();
                if (SUCCEEDED(status) && FAILED(complete)) {
                    stage="popup deferral";
                    status=complete;
                }
            }
            if (!alive || !active(w)) {
                if (controller) controller->Close();
            } else if (FAILED(status)) {
                casioemu::logger::Error("WebView","WebView2 window creation failed (%s, %s, HRESULT 0x%08lX)",
                    windowKind(w->target.kind),stage,static_cast<unsigned long>(status));
                if (!request) result=1;
                close(w,CloseReason::Failure);
                error(L"WebView2 window creation failed ("+std::to_wstring(status)+L").");
            } else {
                w->popupReady=true;
                navigatePopup(w);
                activate(w->hwnd);
            }
            return S_OK;
        };
        auto hr=environment->CreateCoreWebView2Controller(hwnd,
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(finish).Get());
        if (FAILED(hr)) finish(hr,nullptr);
    }

    ~Desktop() {
        if (tasks->receiver) DestroyWindow(tasks->receiver);
    }

    int run(std::map<std::string,std::string> args,const char* executable) {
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
        tasks->receiver=CreateWindowExW(0,windowClass,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,wc.hInstance,this);
        if (!tasks->receiver) return error(L"Cannot create the IPC message window.");
        backend=std::make_unique<Backend>(args,executable);
        selected=backend->selected();
        // Remote capture can leave a visible debugger classified as occluded.
        // Limit the overrides to this environment. WM_SIZE still hides minimized views.
        auto options=Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
        if (options) options->put_AdditionalBrowserArguments(
            L"--disable-backgrounding-occluded-windows --disable-renderer-backgrounding "
            L"--disable-background-timer-throttling --disable-features=CalculateNativeWinOcclusion");
        auto hr=CreateCoreWebView2EnvironmentWithOptions(nullptr,data.c_str(),options.Get(),
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this](HRESULT status,ICoreWebView2Environment* env) -> HRESULT {
                    if (FAILED(status) || !env) {
                        environmentStatus=FAILED(status)?status:E_FAIL;
                        PostQuitMessage(1);
                    } else {
                        environment=env;
                        Text version;
                        const auto versionStatus=env->get_BrowserVersionString(&version.value);
                        if (SUCCEEDED(versionStatus) && version.value)
                            casioemu::logger::Info("WebView","WebView2 runtime version: %s",utf8(version.str()).c_str());
                        else casioemu::logger::Warn("WebView","Cannot read WebView2 runtime version (HRESULT 0x%08lX)",
                            static_cast<unsigned long>(versionStatus));
                        open(nullptr,{selected.id.empty()?WindowKind::Launcher:WindowKind::Emulator,selected.id});
                    }
                    return S_OK;
                }).Get());
        if (FAILED(hr)) return environmentError(hr);
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (msg.message==WM_QUIT && msg.wParam) result=1;
        while (!windows.empty()) close(windows.begin()->second,CloseReason::Shutdown);
        backend.reset();
        { std::lock_guard lock(tasks->mutex);tasks->closed=true;tasks->tasks.clear(); }
        if (result && !environment) return environmentError(environmentStatus);
        return result;
    }
};
}

int RunWindowsWebView(std::map<std::string,std::string> args,const char* executable) try {
    return Desktop{}.run(std::move(args),executable);
} catch (const std::exception& e) {
    casioemu::logger::Error("WebView","Cannot start Windows WebView");
    MessageBoxA(nullptr,e.what(),"CasioEmu",MB_ICONERROR);
    return 1;
}
