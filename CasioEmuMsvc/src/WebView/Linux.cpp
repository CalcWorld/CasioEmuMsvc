#include "Platform/Log.hpp"
#include "../Server/Arguments.hpp"
#include "Bridge.hpp"
#include "WindowManager.hpp"
#include "WebKitHost.hpp"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <libsoup/soup.h>

namespace {
using namespace casioemu::desktop;
using namespace casioemu::desktop::webkit;
std::string_view value(const char* s) { return s?std::string_view(s):std::string_view(); }

// GTK related views inherit the opener's content manager. Bind messages to
// the actual document in the private script world before sending any IPC.
constexpr const char* routeScript=R"JS(
(() => {
    let provide;
    const binding = new Promise(resolve => { provide = resolve; });
    globalThis.casioNativeBinding = binding;
    globalThis.casioNativeBindView = provide;
    if (globalThis.casioNativeView) provide(globalThis.casioNativeView);
    globalThis.casioNativeRoute = async payload => (await binding) + '\n' + payload;
})();
)JS";

void onUi(Task task) {
    // A WebKit/GTK callback is never invoked from a native worker or pipe thread.
    g_idle_add_full(G_PRIORITY_DEFAULT,[](gpointer data)->gboolean {
        auto* fn=static_cast<Task*>(data);
        try { (*fn)(); } catch (...) {}
        return G_SOURCE_REMOVE;
    },new Task(std::move(task)),[](gpointer data){delete static_cast<Task*>(data);});
}

void evaluate(WebKitWebView* view,const std::string& script,GAsyncReadyCallback callback=nullptr,gpointer data=nullptr) {
    webkit_web_view_evaluate_javascript(view,script.c_str(),script.size(),nullptr,nullptr,nullptr,callback,data);
}
void event(WebKitWebView* view,const char* type,const std::string& json) {
    evaluate(view,std::string("window.dispatchEvent(new CustomEvent('")+type+"',{detail:JSON.parse("+
        Json(json).dump(-1,' ',true)+")}))");
}

struct NativeChooser {
    GtkFileChooserNative* dialog;
    GtkWidget* parent;
    gulong parentDestroyed=0;
    PickerMode mode;
    NativeFileChosen chosen;
};
void finishNativeChooser(NativeChooser* state,int response,bool parentDestroyed=false) {
    auto chosen=std::move(state->chosen);
    NativeFileChoice result;
    if(response==GTK_RESPONSE_ACCEPT){
        std::unique_ptr<char,decltype(&g_free)> filename(
            gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(state->dialog)),g_free);
        try {
            if(filename)result.file=selectedPath(std::filesystem::path(filename.get()),state->mode);
            else result.failed=true;
        }catch(...){result.failed=true;}
    }
    if(state->parentDestroyed&&!parentDestroyed)
        g_signal_handler_disconnect(state->parent,state->parentDestroyed);
    g_signal_handlers_disconnect_by_data(state->dialog,state);
    gtk_native_dialog_hide(GTK_NATIVE_DIALOG(state->dialog));
    g_object_unref(state->dialog);
    delete state;
    try{chosen(std::move(result));}catch(...){}
}
void chooseNativeFile(GtkWidget* parent,PickerMode mode,const std::string& name,NativeFileChosen chosen) {
    const bool save=mode==PickerMode::Save;
    const bool folder=mode==PickerMode::ModelFolder;
    if(!parent||!GTK_IS_WINDOW(parent)){chosen({});return;}
    auto* dialog=gtk_file_chooser_native_new(nullptr,GTK_WINDOW(parent),
        folder?GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER:save?GTK_FILE_CHOOSER_ACTION_SAVE:GTK_FILE_CHOOSER_ACTION_OPEN,nullptr,nullptr);
    if(!dialog){chosen({{},true});return;}
    gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(dialog),TRUE);
    auto* chooser=GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_local_only(chooser,TRUE);
    if(!folder && mode!=PickerMode::Text){
        auto* filter=gtk_file_filter_new();
        const bool textFile=save&&name.ends_with(".txt");
        gtk_file_filter_set_name(filter,textFile?"*.txt":"*.package");
        gtk_file_filter_add_pattern(filter,textFile?"*.txt":"*.package");
        gtk_file_filter_add_pattern(filter,textFile?"*.TXT":"*.PACKAGE");
        gtk_file_chooser_add_filter(chooser,filter);
    }
    if(save){
        gtk_file_chooser_set_do_overwrite_confirmation(chooser,TRUE);
        gtk_file_chooser_set_current_name(chooser,name.c_str());
    }
    auto* state=new NativeChooser{dialog,parent,0,mode,std::move(chosen)};
    state->parentDestroyed=g_signal_connect(parent,"destroy",G_CALLBACK(+[](GtkWidget*,gpointer p){
        finishNativeChooser(static_cast<NativeChooser*>(p),GTK_RESPONSE_CANCEL,true);
    }),state);
    g_signal_connect(dialog,"response",G_CALLBACK(+[](GtkNativeDialog*,gint response,gpointer p){
        finishNativeChooser(static_cast<NativeChooser*>(p),response);
    }),state);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(dialog));
}

struct Desktop;
struct Window : WindowState, std::enable_shared_from_this<Window> {
    Desktop& owner;
    GtkWidget* hwnd=nullptr;
    GtkWidget* parent=nullptr;
    WebKitWebView* view=nullptr;
    std::string binding;
    bool checkingClose=false;
    std::shared_ptr<Bridge> bridge;
    Window(Desktop& owner,WindowTarget target) : WindowState(std::move(target)),owner(owner) {}
};

struct Desktop : WindowManager<GtkWidget*,Window> {
    Backend backend;
    casioemu::server::Selection selected;
    WebKitWebContext* context=nullptr;
    WebKitUserContentManager* manager=nullptr;
    uint64_t nextBinding=0;

    Desktop(const std::map<std::string,std::string>& args,const char* exe)
        : backend(args,exe),selected(backend.selected()) {
        const auto data=std::filesystem::path(g_get_user_data_dir())/"CasioEmu"/"WebKit";
        const auto cache=std::filesystem::path(g_get_user_cache_dir())/"CasioEmu"/"WebKit";
        auto* storage=webkit_website_data_manager_new("base-data-directory",data.c_str(),
            "base-cache-directory",cache.c_str(),nullptr);
        context=webkit_web_context_new_with_website_data_manager(storage);
        g_object_unref(storage);
        auto* security=webkit_web_context_get_security_manager(context);
        webkit_security_manager_register_uri_scheme_as_secure(security,"casioemu");
        webkit_security_manager_register_uri_scheme_as_cors_enabled(security,"casioemu");
        webkit_web_context_register_uri_scheme(context,"casioemu",resource,this,nullptr);
        g_signal_connect(context,"download-started",G_CALLBACK(download),this);
        manager=webkit_user_content_manager_new();
        const char* allowed[]={"casioemu://app/*","about:blank",nullptr};
        const auto scripts=std::string(routeScript)+relay;
        auto* script=webkit_user_script_new_for_world(scripts.c_str(),WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,world,allowed,nullptr);
        webkit_user_content_manager_add_script(manager,script);
        webkit_user_script_unref(script);
        g_signal_connect(manager,"script-message-received::casio",G_CALLBACK(message),this);
        webkit_user_content_manager_register_script_message_handler_in_world(manager,"casio",world);
    }

    ~Desktop() {
        while (!windows.empty()) close(windows.begin()->second,CloseReason::Shutdown);
        g_signal_handlers_disconnect_by_data(context,this);
        g_signal_handlers_disconnect_by_data(manager,this);
        g_object_unref(manager);
        g_object_unref(context);
    }

    static void activate(GtkWidget* window) {gtk_widget_show_all(window);gtk_window_present(GTK_WINDOW(window));}
    static bool external(GtkWidget* window,const std::string& url) {
        if (!url.starts_with("https://") && !url.starts_with("http://")) return false;
        GError* error=nullptr;
        bool opened=gtk_show_uri_on_window(GTK_WINDOW(window),url.c_str(),GDK_CURRENT_TIME,&error);
        if (error) g_error_free(error);
        return opened;
    }

    std::shared_ptr<Bridge> makeBridge(const std::shared_ptr<Window>& w) {
        return std::make_shared<Bridge>(backend,onUi,[weak=std::weak_ptr(w)](std::string packet) {
            if (auto active=weak.lock();active && active->view) event(active->view,"casio-native",packet);
        },[weak=std::weak_ptr(w)](const std::string& url) {
            if (auto active=weak.lock()) return external(active->hwnd,url);
            return false;
        },Bridge::Share{},[weak=std::weak_ptr(w)](PickerMode mode,std::string name,NativeFileChosen chosen){
            auto active=weak.lock();
            if(!active){chosen({});return;}
            chooseNativeFile(active->hwnd,mode,name,std::move(chosen));
        });
    }

    static void resource(WebKitURISchemeRequest* request,gpointer data) {
        auto& self=*static_cast<Desktop*>(data);
        auto* view=webkit_uri_scheme_request_get_web_view(request);
        const auto uri=value(webkit_uri_scheme_request_get_uri(request));
        auto it=std::find_if(self.windows.begin(),self.windows.end(),[&](const auto& pair){return pair.second->view==view;});
        g_object_ref(request);
        auto send=[request](casioemu::net::Response res) {
            std::unique_ptr<WebKitURISchemeRequest,decltype(&g_object_unref)> keep(request,g_object_unref);
            auto* bytes=g_bytes_new(res.body.data(),res.body.size());
            auto* input=g_memory_input_stream_new_from_bytes(bytes);
            g_bytes_unref(bytes);
            auto* reply=webkit_uri_scheme_response_new(input,res.body.size());
            g_object_unref(input);
            webkit_uri_scheme_response_set_status(reply,res.status,nullptr);
            if (auto ct=res.headers.find("Content-Type");ct!=res.headers.end())
                webkit_uri_scheme_response_set_content_type(reply,ct->second.c_str());
            auto* headers=soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
            for (const auto& [key,val]:res.headers) soup_message_headers_append(headers,key.c_str(),val.c_str());
            soup_message_headers_append(headers,"Access-Control-Allow-Origin","*");
            webkit_uri_scheme_response_set_http_headers(reply,headers);
            webkit_uri_scheme_request_finish_with_response(request,reply);
            g_object_unref(reply);
        };
        const auto method=value(webkit_uri_scheme_request_get_http_method(request));
        if (it==self.windows.end() || !local(uri) || !it->second->bridge || (method!="GET" && method!="HEAD")) {
            casioemu::net::Response res;res.status=404;send(std::move(res));
            return;
        }
        const auto& w=*it->second;
        const auto path=uri.substr(origin.size());
        if (path.starts_with(packetPrefix)) {
            const auto packet=path.substr(packetPrefix.size());
            const auto query=packet.find('?');
            const auto params=query==packet.npos?std::string_view():packet.substr(query+1);
            // WebKit supplies the originating view; the private binding also
            // rejects an outstanding request from its previous document.
            const bool sameDocument=method=="GET" && !w.binding.empty() &&
                application(value(webkit_web_view_get_uri(view))) &&
                params.starts_with("view=") && params.substr(5)==w.binding;
            send(packetResponse(sameDocument?w.bridge.get():nullptr,packet.substr(0,query)));
        } else w.bridge->resource(std::string(path),std::move(send));
    }

    static void download(WebKitWebContext*,WebKitDownload* item,gpointer) {
        if (auto* view=webkit_download_get_web_view(item))
            g_signal_connect_object(item,"decide-destination",G_CALLBACK(destination),view,G_CONNECT_DEFAULT);
        else webkit_download_cancel(item);
    }
    static gboolean destination(WebKitDownload* item,const gchar* suggested,WebKitWebView* view) {
        auto* top=gtk_widget_get_toplevel(GTK_WIDGET(view));
        auto* parent=GTK_IS_WINDOW(top)?GTK_WINDOW(top):nullptr;
        auto* dialog=gtk_file_chooser_native_new(nullptr,parent,GTK_FILE_CHOOSER_ACTION_SAVE,nullptr,nullptr);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog),TRUE);
        if (suggested && *suggested) gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog),suggested);
        if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog))==GTK_RESPONSE_ACCEPT) {
            auto* uri=gtk_file_chooser_get_uri(GTK_FILE_CHOOSER(dialog));
            if (uri) {
                webkit_download_set_allow_overwrite(item,TRUE);
                webkit_download_set_destination(item,uri);
                g_free(uri);
            } else webkit_download_cancel(item);
        } else webkit_download_cancel(item);
        g_object_unref(dialog);
        return TRUE;
    }

    std::pair<std::shared_ptr<Window>,std::string> routed(JSCValue* payload) {
        if (!jsc_value_is_string(payload)) return {};
        std::unique_ptr<char,decltype(&g_free)> text(jsc_value_to_string(payload),g_free);
        const auto wire=value(text.get());
        const auto separator=wire.find('\n');
        if (!separator || separator==wire.npos) return {};
        for (const auto& [_,w]:windows)
            if (w->binding==wire.substr(0,separator)) return {w,std::string(wire.substr(separator+1))};
        return {};
    }

    static void bindDocument(Window& w) {
        if (w.binding.empty()) w.binding=std::to_string(++w.owner.nextBinding);
        const auto script="globalThis.casioNativeView="+Json(w.binding).dump()+
            "; globalThis.casioNativeBindView?.(globalThis.casioNativeView);";
        webkit_web_view_evaluate_javascript(w.view,script.c_str(),script.size(),world,nullptr,nullptr,nullptr,nullptr);
    }

    static void message(WebKitUserContentManager*,WebKitJavascriptResult* result,gpointer data) {
        auto [source,text]=static_cast<Desktop*>(data)->routed(webkit_javascript_result_get_js_value(result));
        if (!source) return;
        auto& w=*source;
        const std::string_view cmd(text),uri=value(webkit_web_view_get_uri(w.view));
        if (cmd=="emu-activate" && (application(uri) || (w.target.kind==WindowKind::Child && uri=="about:blank")))
            activate(w.hwnd);
        else if (cmd=="emu-close" && application(uri) &&
                 (w.target.kind==WindowKind::Emulator || w.target.kind==WindowKind::Launcher))
            w.owner.requested(source);
        else if (application(uri) && w.bridge) {
            if (pasteText(*w.bridge,cmd,[&](PasteReply reply) {
                if (!gtk_window_is_active(GTK_WINDOW(w.hwnd))) {reply(nullptr);return;}
                gtk_clipboard_request_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),
                    [](GtkClipboard*,const gchar* text,gpointer data) {
                        std::unique_ptr<PasteReply> done(static_cast<PasteReply*>(data));
                        (*done)(text);
                    },new PasteReply(std::move(reply)));
            })) return;
            dispatchMessage(w,*w.bridge,cmd,[&](const std::string& report) {
                if (auto launcher=w.owner.findTarget({WindowKind::Launcher});launcher && launcher->view)
                    event(launcher->view,"casio-launch-result",report);
            });
        }
    }

    static gboolean contextMenu(WebKitWebView*,WebKitContextMenu* menu,GdkEvent*,WebKitHitTestResult* hit,gpointer) {
        if (!webkit_hit_test_result_context_is_editable(hit)) return TRUE;
        for (auto i=webkit_context_menu_get_n_items(menu);i>0;--i) {
            auto* item=webkit_context_menu_get_item_at_position(menu,i-1);
            switch (webkit_context_menu_item_get_stock_action(item)) {
            case WEBKIT_CONTEXT_MENU_ACTION_CUT:
            case WEBKIT_CONTEXT_MENU_ACTION_COPY:
            case WEBKIT_CONTEXT_MENU_ACTION_PASTE:
            case WEBKIT_CONTEXT_MENU_ACTION_DELETE:
            case WEBKIT_CONTEXT_MENU_ACTION_SELECT_ALL:
                break;
            default:
                webkit_context_menu_remove(menu,item);
            }
        }
        return webkit_context_menu_get_n_items(menu)==0;
    }
    static gboolean navigation(WebKitWebView*,WebKitPolicyDecision* decision,WebKitPolicyDecisionType kind,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        if (kind==WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
            auto* response=WEBKIT_RESPONSE_POLICY_DECISION(decision);
            auto* resource=webkit_response_policy_decision_get_response(response);
            auto uri=value(webkit_uri_response_get_uri(resource));
            if (uri.starts_with("blob:")) {
                webkit_policy_decision_download(decision);
                return TRUE;
            }
            return FALSE;
        }
        auto* action=webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        const auto uri=value(webkit_uri_request_get_uri(webkit_navigation_action_get_request(action)));
        if (application(uri) || uri=="about:blank" || uri.starts_with("blob:")) return FALSE;
        webkit_policy_decision_ignore(decision);
        if (webkit_navigation_action_is_user_gesture(action)) external(w.hwnd,std::string(uri));
        return TRUE;
    }
    static void loading(WebKitWebView*,WebKitLoadEvent event,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        if (event==WEBKIT_LOAD_STARTED) {
            w.binding.clear();
            if (w.bridge) w.bridge->close();
            w.bridge=w.owner.makeBridge(w.shared_from_this());
        } else if (event==WEBKIT_LOAD_COMMITTED) bindDocument(w);
    }
    static void titled(WebKitWebView* view,GParamSpec*,gpointer data) {
        if (const auto* title=webkit_web_view_get_title(view);title && *title)
            gtk_window_set_title(GTK_WINDOW(static_cast<Window*>(data)->hwnd),title);
    }
    static void shown(WebKitWebView* view,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        if (w.target.kind==WindowKind::Child && w.binding.empty() &&
            value(webkit_web_view_get_uri(view))=="about:blank") bindDocument(w);
        auto* properties=webkit_web_view_get_window_properties(view);
        GdkRectangle rect{};
        webkit_window_properties_get_geometry(properties,&rect);
        if (rect.width>0 && rect.height>0)
            gtk_window_resize(GTK_WINDOW(w.hwnd),std::clamp(rect.width,100,2560),std::clamp(rect.height,100,1700));
        activate(w.hwnd);
    }
    static gboolean loadFailed(WebKitWebView*,WebKitLoadEvent stage,const gchar*,GError* error,gpointer) {
        if (!g_error_matches(error,WEBKIT_NETWORK_ERROR,WEBKIT_NETWORK_ERROR_CANCELLED))
            casioemu::logger::Warn("WebView","WebKitGTK load failed (stage %d, code %d)",int(stage),error->code);
        return FALSE;
    }
    static void failed(WebKitWebView* view,WebKitWebProcessTerminationReason reason,gpointer data) {
        casioemu::logger::Error("WebView","WebKitGTK process terminated (reason %d)",int(reason));
        auto& w=*static_cast<Window*>(data);
        if (w.retryRenderer()) webkit_web_view_reload(view);
        else w.owner.close(w.shared_from_this(),CloseReason::Failure);
    }
    static GtkWidget* popup(WebKitWebView*,WebKitNavigationAction* action,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        const auto uri=value(webkit_uri_request_get_uri(webkit_navigation_action_get_request(action)));
        if (!application(uri) && !uri.empty() && uri!="about:blank") {
            if (webkit_navigation_action_is_user_gesture(action)) external(w.hwnd,std::string(uri));
            return nullptr;
        }
        auto path=local(uri)?uri.substr(origin.size()):std::string_view();
        auto target=path.empty()?WindowTarget{WindowKind::Child}:WindowTarget::local(std::wstring(path.begin(),path.end()));
        if (auto existing=w.owner.findTarget(target)) {activate(existing->hwnd);return nullptr;}
        auto child=w.owner.open(w.shared_from_this(),std::move(target));
        return child?GTK_WIDGET(child->view):nullptr;
    }

    static void confirmClosed(GObject* object,GAsyncResult* result,gpointer data) {
        std::unique_ptr<std::weak_ptr<Window>> weak(static_cast<std::weak_ptr<Window>*>(data));
        GError* error=nullptr;
        auto* allowed=webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(object),result,&error);
        if (auto w=weak->lock()) {
            w->checkingClose=false;
            if (!allowed || !jsc_value_is_boolean(allowed) || jsc_value_to_boolean(allowed)) w->owner.requested(w);
        }
        if (allowed) g_object_unref(allowed);
        if (error) g_error_free(error);
    }
    static gboolean topClose(GtkWidget*,GdkEvent*,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        if ((w.target.kind==WindowKind::Launcher || w.target.kind==WindowKind::Emulator) && application(value(webkit_web_view_get_uri(w.view)))) {
            if (!w.checkingClose) {
                w.checkingClose=true;
                evaluate(w.view,"window.dispatchEvent(new Event('emu-before-close',{cancelable:true}))",
                    confirmClosed,new std::weak_ptr<Window>(w.weak_from_this()));
            }
        } else w.owner.requested(w.shared_from_this());
        return TRUE;
    }
    static void viewClose(WebKitWebView*,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        topClose(w.hwnd,nullptr,data);
    }

    void requested(const std::shared_ptr<Window>& w) {
        if (w->quitsOnRequestedClose()) {
            backend.cancelAuthorization();
            gtk_main_quit(); // Existing shutdown closes every view and stops all workers.
        } else close(w,CloseReason::Requested);
    }
    void close(std::shared_ptr<Window> w,CloseReason reason) {
        if (!windows.erase(w->hwnd)) return;
        if (w->target.kind==WindowKind::Launcher) backend.cancelAuthorization();
        const auto action=afterClose(*w,reason);
        if (action==CloseAction::StopInstance) backend.stop(w->target.instance);
        else if (action==CloseAction::ShowLauncher) {
            if (auto home=findTarget({WindowKind::Launcher});home) {
                if (!gtk_widget_get_visible(home->hwnd)) activate(home->hwnd);
            } else open({}, {WindowKind::Launcher});
        }
        for (auto& child:childrenOf(w->hwnd)) close(child,reason);
        w->bridge->close();
        g_signal_handlers_disconnect_by_data(w->view,w.get());
        g_signal_handlers_disconnect_by_data(w->hwnd,w.get());
        gtk_widget_destroy(w->hwnd);
        w->view=nullptr;
        auto home=findTarget({WindowKind::Launcher});
        if (gtk_main_level() && (windows.empty() ||
            (windows.size()==1 && home && !gtk_widget_get_visible(home->hwnd)))) gtk_main_quit();
    }

    void size(const std::shared_ptr<Window>& w) {
        int width=1180,height=820;
        if (w->target.kind==WindowKind::Emulator) {
            auto* display=gdk_display_get_default();
            auto* monitor=gdk_display_get_primary_monitor(display);
            if (!monitor && gdk_display_get_n_monitors(display)) monitor=gdk_display_get_monitor(display,0);
            GdkRectangle work{0,0,1180,820};
            if (monitor) gdk_monitor_get_workarea(monitor,&work);
            height=work.height;
            auto ratio=selected.width>0 && selected.height>0?double(selected.width)/selected.height:0.55;
            width=std::min(work.width,static_cast<int>(height*ratio));
        }
        gtk_window_set_default_size(GTK_WINDOW(w->hwnd),std::max(100,width),std::max(100,height));
    }

    std::shared_ptr<Window> open(const std::shared_ptr<Window>& opener,WindowTarget target) {
        auto w=std::make_shared<Window>(*this,std::move(target));
        w->hwnd=gtk_window_new(GTK_WINDOW_TOPLEVEL);
        w->parent=w->target.followsOpener()&&opener?opener->hwnd:nullptr;
        if (opener)
            w->view=WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,"related-view",opener->view,"user-content-manager",manager,nullptr));
        else
            w->view=WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,"web-context",context,"user-content-manager",manager,nullptr));
        // The launcher opens a window after the asynchronous launch response.
        auto* settings=webkit_web_view_get_settings(w->view);
        webkit_settings_set_javascript_can_open_windows_automatically(settings,TRUE);
        webkit_settings_set_enable_developer_extras(settings,enableWebInspector);
        windows[w->hwnd]=w;
        w->bridge=makeBridge(w);
        gtk_window_set_title(GTK_WINDOW(w->hwnd),"CasioEmu");
        gtk_container_add(GTK_CONTAINER(w->hwnd),GTK_WIDGET(w->view));
        size(w);
        g_signal_connect(w->hwnd,"delete-event",G_CALLBACK(topClose),w.get());
        g_signal_connect(w->view,"close",G_CALLBACK(viewClose),w.get());
        g_signal_connect(w->view,"create",G_CALLBACK(popup),w.get());
        g_signal_connect(w->view,"ready-to-show",G_CALLBACK(shown),w.get());
        g_signal_connect(w->view,"notify::title",G_CALLBACK(titled),w.get());
        g_signal_connect(w->view,"context-menu",G_CALLBACK(contextMenu),w.get());
        g_signal_connect(w->view,"decide-policy",G_CALLBACK(navigation),w.get());
        g_signal_connect(w->view,"load-failed",G_CALLBACK(loadFailed),w.get());
        g_signal_connect(w->view,"load-changed",G_CALLBACK(loading),w.get());
        g_signal_connect(w->view,"web-process-terminated",G_CALLBACK(failed),w.get());
        if (!opener) {
            activate(w->hwnd);
            auto page=std::string(origin)+"/";
            if (w->target.kind==WindowKind::Emulator) page+="emu/#?id="+w->target.instance;
            webkit_web_view_load_uri(w->view,page.c_str());
        }
        return w;
    }

    int run() {
        open({}, {selected.id.empty()?WindowKind::Launcher:WindowKind::Emulator,selected.id});
        gtk_main();
        return 0;
    }
};
}

int RunLinuxWebView(std::map<std::string,std::string> args,const char* executable) try {
    if (!gtk_init_check(nullptr,nullptr)) {
        casioemu::logger::Error("WebView","Cannot open GTK display. Use headless=1 for the network service.");
        return 1;
    }
    return Desktop(args,executable).run();
} catch (const std::exception& e) {
    casioemu::logger::Error("WebView","Cannot start Linux WebView");
    std::fprintf(stderr,"Cannot start Linux WebView: %s\n",e.what());
    return 1;
}
