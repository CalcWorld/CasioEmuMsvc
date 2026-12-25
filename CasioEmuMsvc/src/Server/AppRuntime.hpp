#pragma once
#include "Transport/Transport.hpp"
#include <filesystem>
#include <map>
#include <optional>

namespace casioemu::server {
struct RuntimeConfig {
    std::string host;
    unsigned port, instanceLimit;
    bool modelTransfer, desktop;
    std::filesystem::path webroot, models;
    std::optional<std::filesystem::path> model;
    RuntimeConfig(const std::map<std::string,std::string>& args,const char* executable,bool desktop=false);
};

struct Selection {
    std::string id;
    int width=0,height=0;
};

class AppRuntime {
    struct State;
    std::unique_ptr<State> state;
public:
    AppRuntime(const RuntimeConfig&,const char* executable,unsigned generation);
    ~AppRuntime();
    Selection selected(bool launch);
    std::filesystem::path localModelFolder(const std::string& id) const;
    size_t modelCount() const;
    bool modelTransferEnabled() const;
    void startListeners();
#ifdef __ANDROID__
    std::string shortcutModel(const std::filesystem::path& folder);
    void setForeground(bool foreground);
    void completeAndroidAuthorization(std::string grant);
#endif
    void cancelAuthorization();
    bool canOpenVerification(std::string_view url);
    void stopInstance(const std::string& id);
    net::Response dispatch(net::Request&);
    net::Response desktopRequest(net::Request);
    net::Response desktopResource(net::Request);
    net::Session connect(const net::Request&,net::Wake);
    net::Session desktopConnect(std::string id,net::Wake);
};
}
