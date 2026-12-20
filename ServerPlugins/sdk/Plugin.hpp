#pragma once
#define CE_PLUGIN
#include "Plugin.h"
#include "json.hpp"
#include <stdexcept>

namespace plugin {
using Json = nlohmann::json;
struct Host {
    const CE_Host* host;
    Json request(const char* method, const Json& args = Json::object()) const {
        auto result = Json::parse(host->request(host->context, method, args.dump().c_str()));
        if (result.contains("error")) throw std::runtime_error(result.at("error").get<std::string>());
        return result.at("result");
    }
};
Json invoke(Host, std::string_view method, const Json& args);
}

// Include in one translation unit. Never propagate exceptions across the ABI.
extern "C" CE_EXPORT const char* casio_plugin_v1(const CE_Host* host, const char* method, const char* args) {
    static std::string reply;
    try {
        if (host->abi != 1) return nullptr;
        reply = plugin::invoke({host}, method, plugin::Json::parse(args)).dump();
        return reply.c_str();
    } catch (...) { return nullptr; }
}
