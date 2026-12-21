#pragma once
#include "../../third_party/nlohmann/json.hpp"
#include "../../../Plugins/sdk/Plugin.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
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
    J tabs(bool direct) const;
    J sample(const std::string& id, const std::string& key, uint64_t now, bool direct);
    J action(const std::string& id, const J& input, bool direct);
    std::vector<std::string> endpoints() const;
    J post(const std::string& endpoint, const std::string& body);
};
}
