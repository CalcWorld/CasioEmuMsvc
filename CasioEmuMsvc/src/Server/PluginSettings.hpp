#pragma once
#include "../../third_party/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace casioemu::server::settings {
using Json=nlohmann::json;

inline bool accepts(const Json& field,const Json& value) {
    const auto& type=field.at("type");
    if (type=="boolean") return value.is_boolean();
    if (type=="string") return value.is_string();
    if (type=="enum") {
        const auto& options=field.at("options");
        return value.is_string() && std::find(options.begin(),options.end(),value)!=options.end();
    }
    if (type!="integer" && type!="number") return false;
    if (!value.is_number() || !std::isfinite(value.get<double>())) return false;
    if (type=="integer" && (!value.is_number_integer() || std::abs(value.get<double>())>9007199254740991.0)) return false;
    return (!field.contains("min") || value>=field["min"]) && (!field.contains("max") || value<=field["max"]);
}

// Normalize manifest declarations once. Saved settings follow the current schema;
// HTTP writes must provide complete validated values.
inline void normalize(Json& item) {
    auto& values=item.at("settings");
    if (!values.is_object()) throw std::invalid_argument("Expected settings object");
    auto& schema=item["schema"]=Json::object();
    for (auto& [key,value]:values.items()) {
        auto& field=schema[key];
        field=value.is_boolean()?Json{{"type","boolean"},{"default",value}}:value;
        auto invalid=[&]{throw std::invalid_argument("Invalid setting: "+key);};
        if (!field.contains("type") || !field.contains("default")) invalid();
        const auto& type=field["type"];
        if (type=="enum") {
            if (!field.contains("options") || !field["options"].is_array()) invalid();
            for (const auto& option:field["options"]) if (!option.is_string()) invalid();
        }
        for (const char* bound:{"min","max"}) if (field.contains(bound) &&
            !(type=="number"?field[bound].is_number():type=="integer" && field[bound].is_number_integer())) invalid();
        if (!accepts(field,field["default"])) invalid();
        value=field["default"];
    }
}

inline void restore(Json& item,const Json& config) {
    if (!config.contains("enabled") || !config["enabled"].is_boolean() ||
        !config.contains("settings") || !config["settings"].is_object())
        throw std::invalid_argument("Invalid plugin configuration");
    item["enabled"]=config["enabled"];
    for (const auto& [key,value]:config["settings"].items())
        if (item["schema"].contains(key) && accepts(item["schema"][key],value))
            item["settings"][key]=value;
}

inline bool valid(const Json& config,const Json& schema) {
    if (config.size()!=2 || !config.contains("enabled") || !config["enabled"].is_boolean() ||
        !config.contains("settings") || !config["settings"].is_object() || config["settings"].size()!=schema.size()) return false;
    for (const auto& [key,value]:config["settings"].items())
        if (!schema.contains(key) || !accepts(schema[key],value)) return false;
    return true;
}
}
