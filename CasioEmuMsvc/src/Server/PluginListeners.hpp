#pragma once
#include "Plugins.hpp"
#include "Platform/Log.hpp"
#include "Transport/Transport.hpp"
#include <future>
#include <thread>

namespace casioemu::server {
// The main HTTP service handles matching ports. A dedicated listener exposes
// exactly one plugin path and has no access to the general HTTP router.
class PluginListeners {
    using Handler=std::function<net::Response(const net::Request&,unsigned)>;
    struct Listener {
        unsigned port;
        std::atomic<bool> stopping=false;
        std::thread thread;
        explicit Listener(unsigned value):port(value) {}
        ~Listener() {
            stopping=true;
            if (thread.joinable()) thread.join();
        }
    };
    const unsigned mainPort;
    Handler handle;
    std::mutex mutex;
    std::map<std::string,std::unique_ptr<Listener>> active;
    std::map<std::string,std::string> errors;

    std::unique_ptr<Listener> bind(unsigned port) {
        auto listener=std::make_unique<Listener>(port);
        std::promise<void> started;
        auto ready=started.get_future();
        listener->thread=std::thread([this,state=listener.get(),started=std::move(started)]() mutable {
            bool bound=false;
            try {
                net::Service service;
                service.port=state->port;
                service.httpBodyLimit=net::pluginBodyBytes;
                service.http=[this,state](const net::Request& req){return handle(req,state->port);};
                service.onListen=[&]{bound=true;started.set_value();};
                service.run(state->stopping);
            } catch (...) {
                state->stopping=true;
                if (!bound) started.set_exception(std::current_exception());
            }
        });
        ready.get();
        return listener;
    }

public:
    Plugins modules;
    PluginListeners(const char* executable,unsigned sharedPort,Handler handler,
                    std::function<nlohmann::json(const std::string&,const nlohmann::json&,const CE_Stream*)> request)
        : mainPort(sharedPort),handle(std::move(handler)),modules(executable,"service",std::move(request)) {}
    ~PluginListeners() { stop(); }

    void start() {
        for (const auto& item:modules.list())
            if (!item.contains("error") && item.at("scope")=="service" && item.at("enabled").get<bool>())
                reload(item.at("id"));
    }

    void stop() {
        std::lock_guard lock(mutex);
        active.clear();
        modules.stopServices();
    }

    bool save(const std::string& id,const nlohmann::json& config) {
        std::lock_guard lock(mutex);
        if (!modules.save(id,config)) return false;
        errors.erase(id);
        return true;
    }

    int reload(const std::string& id) {
        logger::Debug("Plugin","%s: service reload requested",id.c_str());
        std::lock_guard lock(mutex);
        std::unique_ptr<Listener> next;
        bool reuse=false, prepared=false;
        try {
            bool loaded=modules.reloadService(id,[&](unsigned port) {
                prepared=true;
                if (!port || port==mainPort) return;
                auto it=active.find(id);
                reuse=it!=active.end() && it->second->port==port && !it->second->stopping;
                if (!reuse) {
                    logger::Debug("Plugin","%s: binding service listener on port %u",id.c_str(),port);
                    next=bind(port);
                    logger::Debug("Plugin","%s: service listener bound on port %u",id.c_str(),port);
                }
            });
            logger::Debug("Plugin","%s: service module reload returned %s",id.c_str(),loaded?"success":"failure");
            errors.erase(id);
            if (!loaded) {
                if (prepared) active.erase(id);
                return 400;
            }
        } catch (const std::exception& e) {
            // The existing card exposes the failure text. Record the stage,
            // not arbitrary new data from paths or third-party exceptions.
            logger::Debug("Plugin","%s: service reload exception",id.c_str());
            errors[id]=e.what();
            return 503;
        }
        // Never join a listener while holding the plugin module lock.
        if (next) active[id]=std::move(next);
        else if (!reuse) active.erase(id);
        logger::Debug("Plugin","%s: service reload complete",id.c_str());
        return 204;
    }

    nlohmann::json list() {
        std::lock_guard lock(mutex);
        auto items=modules.list();
        for (auto& item:items) {
            const auto& id=item.at("id").get_ref<const std::string&>();
            if (auto it=active.find(id);it!=active.end() && it->second->stopping) {
                item["running"]=false;
                item["pending"]=true;
                item.erase("activePort");
                item["failure"]="Plugin listener stopped";
            }
            if (auto it=errors.find(id);it!=errors.end())
                item["failure"]=it->second;
        }
        return items;
    }
};
}
