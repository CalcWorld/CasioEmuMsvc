#pragma once
#include "../../third_party/nlohmann/json.hpp"
#include "../../../Plugins/sdk/Plugin.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

namespace casioemu { struct DebugEventBus; }
namespace casioemu::server {
class Plugins {
    using J = nlohmann::json;
    using Request = std::function<J(const std::string&, const J&, const CE_Stream*)>;
    struct Module;
    std::filesystem::path root;
    Request request;
    std::map<std::string, std::string> failures;
    bool reportPending=false;
    std::mutex configLock;
    mutable std::shared_mutex moduleLock;
    std::string scope;
    bool serviceLoaded=false;
    void load(const std::string& id,const J& item,DebugEventBus* events);
    std::map<std::string, std::unique_ptr<Module>> loaded;
    J scan() const;
public:
    Plugins(const char* executable, const char* scope, Request request, DebugEventBus* events=nullptr);
    bool hasHooks() const;
    ~Plugins();
    J list();
    bool save(const std::string& id, const J& config);
    void tick(uint64_t now);
    J takeFailures();
    J tabs() const;
    J sample(const std::string& id, const std::string& key, uint64_t now);
    J action(const std::string& id, const J& input);
    struct Endpoint { std::string id,path; unsigned port; };
    std::vector<Endpoint> endpoints() const;
    void startService();
    bool reloadService(const std::string& id);
    void listenerFailure(const std::string& id,std::string message);
    bool endpoint(const std::string& path,unsigned port) const;
    J post(const std::string& endpoint,unsigned port,const std::string& body,const Request& handler);
};
}
