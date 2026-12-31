#define NOMINMAX
#include "AppRuntime.hpp"
#include "Arguments.hpp"
#include "HttpRoutes.hpp"
#include <charconv>

namespace casioemu::server {
RuntimeConfig::RuntimeConfig(const std::map<std::string,std::string>& args,const char* executable,bool native)
    : desktop(native) {
    auto number=[&](const char* key,unsigned fallback,unsigned min,unsigned max) {
        if (!args.contains(key)) return fallback;
        const auto& text=args.at(key);
        const auto end=text.data()+text.size();
        unsigned value=0;
        const auto parsed=std::from_chars(text.data(),end,value);
        if (parsed.ec!=std::errc{} || parsed.ptr!=end || value<min || value>max)
            throw std::runtime_error(std::string("Invalid ")+key);
        return value;
    };
    if (!desktop && args.contains("ws")) throw std::runtime_error("Use port= instead of ws=");
    port=desktop?defaultPort:number("port",defaultPort,1,65535);
    instanceLimit=number("max_instances",0,0,UINT32_MAX);
    modelTransfer=number("model_transfer",1,0,1)!=0;
    host=!desktop && args.contains("host")?args.at("host"):"127.0.0.1";
    if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_:")!=std::string::npos)
        throw std::runtime_error("Invalid host");
    if (args.contains("webroot")) {
        webroot=args.at("webroot");
        if (webroot.empty()) throw std::runtime_error("Invalid webroot");
    }
    if (desktop) {
#if !defined(CASIOEMU_EMBED_FRONTEND) && !defined(__ANDROID__)
        if (webroot.empty()) throw std::runtime_error("This build needs webroot=<frontend directory> or imgui=1.");
#endif
        if (!webroot.empty() && !fs::is_regular_file(webroot/"index.html"))
            throw std::runtime_error("Missing index.html in the specified webroot.");
    }
    models=args.contains("models")?fs::path(args.at("models")):fs::path("models");
    if (!args.contains("models") && !fs::exists(models))
        models=fs::absolute(executable).parent_path()/"models";
    if (args.contains("model")) model=args.at("model");
}

struct AppRuntime::State {
    Catalog catalog;
    LocalModels local;
    InstanceManager instances;
    PluginListeners listeners;
    HttpRoutes routes;
    const bool modelTransfer;
    std::atomic<bool> firmwareStop=false;
    std::thread firmware;

    State(const RuntimeConfig& options,const char* executable,unsigned generation)
        : local(catalog,options.models), instances{catalog,executable,{options.instanceLimit}},
          listeners(executable,options.desktop?0:options.port,
                    [this](const auto& req,unsigned port){return routes.pluginEndpoint(req,port);},
                    [this](const auto& method,const auto& args,const CE_Stream* io){
                        if (method=="activity") return instances.slots.activity();
                        if (method=="locale") return routes.pluginLocale();
                        return instances.pluginRequest(method,args,io);
                    }),
          routes(local,instances,listeners,options.port,generation,options.modelTransfer,options.desktop),
          modelTransfer(options.modelTransfer) {
        if (fs::is_directory(options.models)) local.scan(true);
        if (options.model) catalog.add(*options.model,true,true);
        routes.configure(options.webroot);
        firmware=std::thread([this]{catalog.inspectWaiting(firmwareStop);});
    }
    ~State() {
        firmwareStop=true;
        listeners.stop();
        catalog.stopAll();
        if(firmware.joinable())firmware.join();
    }
};

AppRuntime::AppRuntime(const RuntimeConfig& config,const char* executable,unsigned generation)
    : state(std::make_unique<State>(config,executable,generation)) {}
AppRuntime::~AppRuntime()=default;
bool AppRuntime::modelTransferEnabled() const {return state->modelTransfer;}

Selection AppRuntime::selected(bool launch) {
    Selection result{state->catalog.selected};
    if (!result.id.empty()) {
        if (launch && !state->instances.start(result.id)) throw std::runtime_error("Cannot launch selected model");
        if (auto model=state->catalog.find(result.id)) {
            std::lock_guard lock(model->mutex);
            result.width=model->info.at("width");
            result.height=model->info.at("height");
        }
    }
    return result;
}

std::filesystem::path AppRuntime::localModelFolder(const std::string& id) const {
    auto entry=state->catalog.find(id);
    if (!entry || id.empty()) return {};
    std::lock_guard lock(entry->mutex);
    return entry->folder;
}

size_t AppRuntime::modelCount() const { return state->catalog.list()["models"].size(); }

void AppRuntime::startListeners() { state->listeners.start(); }
#ifdef __ANDROID__
std::string AppRuntime::shortcutModel(const std::filesystem::path& folder) {
    return state->catalog.add(folder,true,false);
}
void AppRuntime::setForeground(bool active) { state->instances.slots.setForeground(active); }
void AppRuntime::completeAndroidAuthorization(std::string grant) { state->routes.completeAndroidAuthorization(grant); }
#endif
void AppRuntime::cancelAuthorization() { state->routes.cancelAuthorization(); }
bool AppRuntime::canOpenVerification(std::string_view url) { return state->routes.canOpenVerification(url); }

void AppRuntime::stopInstance(const std::string& id) {
    if (auto entry=state->catalog.find(id))
        if (auto instance=entry->get()) instance->stop();
}
net::Response AppRuntime::dispatch(net::Request& req) { return state->routes.dispatch(req); }
net::Response AppRuntime::desktopRequest(net::Request req) {
    if (!req.path.starts_with("/api/")) { net::Response reply; reply.status=404; return reply; }
    req.desktop=true;
    return state->routes.dispatch(req);
}
net::Response AppRuntime::desktopResource(net::Request req) {
    req.desktop=true;
    return state->routes.resource(req);
}
net::Session AppRuntime::connect(const net::Request& req,net::Wake wake) {
    return state->routes.connect(req,std::move(wake));
}
net::Session AppRuntime::desktopConnect(std::string id,net::Wake wake) {
    net::Request req;
    req.id=std::move(id);
    req.desktop=true;
    return connect(req,std::move(wake));
}
}
