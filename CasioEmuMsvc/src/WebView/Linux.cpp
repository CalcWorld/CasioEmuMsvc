#include "../Server/Arguments.hpp"
#include "Bridge.hpp"
#include "WindowManager.hpp"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <libsoup/soup.h>
#include <chrono>
#include <cstring>

namespace {
using namespace casioemu::desktop;
constexpr std::string_view origin="casioemu://app";
constexpr const char* world="CasioEmu";
constexpr const char* relay=R"JS(
document.addEventListener('casio-native-request',event=>{
    const message=event.detail;
    if (typeof message!=='string') return;
    if ((location.protocol==='casioemu:' && location.hostname==='app') ||
        (location.href==='about:blank' && message==='emu-activate'))
        window.webkit.messageHandlers.casio.postMessage(message);
});
// Keep the native handler inside the isolated top-frame world. Only the
// current document's outstanding packet can be read.
document.addEventListener('casio-native-read',async event=>{
    if (location.protocol!=='casioemu:' || location.hostname!=='app') return;
    const id=Number(event.detail);
    if (!Number.isSafeInteger(id)) return;
    let bytes;
    try {bytes=await window.webkit.messageHandlers.casioPacket.postMessage(id)} catch {}
    const data=bytes instanceof ArrayBuffer ? bytes : null;
    window.postMessage({type:'casio-native-packet',id,data},'*',data?[data]:[]);
});
)JS";

std::string_view value(const char* s) { return s?std::string_view(s):std::string_view(); }

bool local(std::string_view uri) {
    return uri.size()>origin.size() && uri.starts_with(origin) && uri[origin.size()]=='/';
}
bool application(std::string_view uri) {
    if (!local(uri)) return false;
    auto path=uri.substr(origin.size());
    path=path.substr(0,path.find_first_of("?#"));
    return path=="/" || path=="/index.html" || path=="/emu" || path=="/emu/" ||
        path=="/debugger" || path=="/debugger/";
}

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

struct Desktop;
struct Window : std::enable_shared_from_this<Window> {
    Desktop& owner;
    GtkWidget* hwnd=nullptr;
    GtkWidget* parent=nullptr;
    WebKitWebView* view=nullptr;
    WebKitUserContentManager* manager=nullptr;
    WindowTarget target;
    bool checkingClose=false,stopOnClose=false;
    std::chrono::steady_clock::time_point recovery{};
    std::shared_ptr<Bridge> bridge;
    Window(Desktop& owner,WindowTarget target) : owner(owner),target(std::move(target)) {}
};

struct Desktop : WindowManager<GtkWidget*,Window> {
    Backend backend;
    casioemu::server::Selection selected;
    WebKitWebContext* context=nullptr;
    bool stopping=false;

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
    }

    ~Desktop() {
        stopping=true;
        while (!windows.empty()) close(windows.begin()->second);
        g_signal_handlers_disconnect_by_data(context,this);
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
            webkit_uri_scheme_response_set_http_headers(reply,headers);
            webkit_uri_scheme_request_finish_with_response(request,reply);
            g_object_unref(reply);
        };
        if (it!=self.windows.end() && local(uri) && it->second->bridge &&
            (value(webkit_uri_scheme_request_get_http_method(request))=="GET" ||
             value(webkit_uri_scheme_request_get_http_method(request))=="HEAD")) {
            it->second->bridge->resource(std::string(uri.substr(origin.size())),std::move(send));
        } else {
            casioemu::net::Response res;res.status=404;send(std::move(res));
        }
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

    static gboolean readPacket(WebKitUserContentManager*,JSCValue* value,WebKitScriptMessageReply* reply,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        if (!w.bridge || !application(value(webkit_web_view_get_uri(w.view))) || !jsc_value_is_number(value))
            return FALSE;
        const auto id=jsc_value_to_double(value);
        if (!(id>0 && id<=UINT32_MAX) || static_cast<unsigned>(id)!=id) return FALSE;
        auto packet=w.bridge->binaryPacket(static_cast<unsigned>(id));
        if (!packet) return FALSE;
        // JSC owns the writable copy. The original may be shared by clients.
        auto* bytes=g_malloc(packet->size());
        std::memcpy(bytes,packet->data(),packet->size());
        auto* buffer=jsc_value_new_array_buffer(jsc_value_get_context(value),bytes,packet->size(),g_free,bytes);
        if (!buffer) {
            g_free(bytes);
            return FALSE;
        }
        webkit_script_message_reply_return_value(reply,buffer);
        g_object_unref(buffer);
        return TRUE;
    }

    static void message(WebKitUserContentManager*,WebKitJavascriptResult* result,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        auto payload=webkit_javascript_result_get_js_value(result);
        if (!jsc_value_is_string(payload)) return;
        auto* text=jsc_value_to_string(payload);
        if (!text) return;
        std::unique_ptr<char,decltype(&g_free)> owned(text,g_free);
        const std::string_view cmd(text),uri=value(webkit_web_view_get_uri(w.view));
        if (cmd=="emu-activate" && (application(uri) || (w.target.kind==WindowKind::Child && uri=="about:blank")))
            activate(w.hwnd);
        else if (application(uri)) {
            if (cmd=="emu-stop-on-close") w.stopOnClose=true;
            else if (cmd=="emu-keep-on-close") w.stopOnClose=false;
            else if (cmd.starts_with("emu-launch-report:") && w.target.kind==WindowKind::Emulator) {
                auto report=Json::parse(cmd.substr(std::string_view("emu-launch-report:").size()),nullptr,false);
                if (!report.is_object() || !report.contains("id") || report.at("id")!=w.target.instance) return;
                if (auto launcher=w.owner.findTarget({WindowKind::Launcher});launcher && launcher->view)
                    event(launcher->view,"casio-launch-result",report.dump());
            } else if (w.bridge) w.bridge->message(cmd);
        }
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
            if (w.bridge) w.bridge->close();
            w.bridge=w.owner.makeBridge(w.shared_from_this());
        }
    }
    static void titled(WebKitWebView* view,GParamSpec*,gpointer data) {
        if (const auto* title=webkit_web_view_get_title(view);title && *title)
            gtk_window_set_title(GTK_WINDOW(static_cast<Window*>(data)->hwnd),title);
    }
    static void shown(WebKitWebView* view,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        auto* properties=webkit_web_view_get_window_properties(view);
        GdkRectangle rect{};
        webkit_window_properties_get_geometry(properties,&rect);
        if (rect.width>0 && rect.height>0)
            gtk_window_resize(GTK_WINDOW(w.hwnd),std::clamp(rect.width,100,2560),std::clamp(rect.height,100,1700));
        activate(w.hwnd);
    }
    static void failed(WebKitWebView* view,WebKitWebProcessTerminationReason,gpointer data) {
        auto& w=*static_cast<Window*>(data);
        auto now=std::chrono::steady_clock::now();
        if (w.target.kind!=WindowKind::Child && now-w.recovery>std::chrono::seconds(10)) {
            w.recovery=now;
            webkit_web_view_reload(view);
        } else w.owner.close(w.shared_from_this());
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
        if (w.target.kind==WindowKind::Launcher && application(value(webkit_web_view_get_uri(w.view)))) {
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
        if (w->target.kind==WindowKind::Launcher && hasEmulator()) {
            backend.cancelAuthorization();
            gtk_widget_hide(w->hwnd);
        } else close(w,true);
    }
    void close(std::shared_ptr<Window> w,bool requested=false) {
        if (!windows.erase(w->hwnd)) return;
        if (w->target.kind==WindowKind::Launcher) backend.cancelAuthorization();
        if (w->target.kind==WindowKind::Emulator) {
            if ((!requested || w->stopOnClose) && !stopping) backend.stop(w->target.instance);
            else if (!hasEmulator() && !stopping) {
                if (auto home=findTarget({WindowKind::Launcher});home) {
                    if (!gtk_widget_get_visible(home->hwnd)) activate(home->hwnd);
                } else open({}, {WindowKind::Launcher});
            }
        }
        for (auto& child:childrenOf(w->hwnd)) close(child);
        w->bridge->close();
        g_signal_handlers_disconnect_by_data(w->manager,w.get());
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
        auto* manager=webkit_user_content_manager_new();
        const char* allowed[]={"casioemu://app/*","about:blank",nullptr};
        auto* script=webkit_user_script_new_for_world(relay,WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,world,allowed,nullptr);
        webkit_user_content_manager_add_script(manager,script);
        webkit_user_script_unref(script);
        if (opener)
            w->view=WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,"related-view",opener->view,"user-content-manager",manager,nullptr));
        else
            w->view=WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,"web-context",context,"user-content-manager",manager,nullptr));
        w->manager=manager;
        g_signal_connect(manager,"script-message-received::casio",G_CALLBACK(message),w.get());
        webkit_user_content_manager_register_script_message_handler_in_world(manager,"casio",world);
        g_signal_connect(manager,"script-message-with-reply-received::casioPacket",G_CALLBACK(readPacket),w.get());
        webkit_user_content_manager_register_script_message_handler_with_reply(manager,"casioPacket",world);
        g_object_unref(manager);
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
        g_signal_connect(w->view,"decide-policy",G_CALLBACK(navigation),w.get());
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
        std::fprintf(stderr,"Cannot open the GTK display. Use headless=1 for the network service.\n");
        return 1;
    }
    return Desktop(args,executable).run();
} catch (const std::exception& e) {
    std::fprintf(stderr,"Cannot start Linux WebView: %s\n",e.what());
    return 1;
}
