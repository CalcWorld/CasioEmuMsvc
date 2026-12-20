#include "Plugin.hpp"
#include <sstream>

namespace plugin {
Json invoke(Host host, std::string_view method, const Json& args) {
    static unsigned samples = 0;
    static bool hex = true;
    if (method=="init") {
        hex = args.at("hex");
        return {{"tab",{{"title","name"}}}};
    }
    if (method=="shutdown") return nullptr;
    if (method!="action") throw std::invalid_argument("method");
    auto action = args.at("action");
    if (action=="sample") ++samples;
    else if (action=="reset") samples=0;
    else if (action!="open") throw std::invalid_argument("action");

    auto cpu = host.request("cpu");
    Json names = Json::array();
    auto selected = args.at("values").value("register","PC");
    std::ostringstream value;
    for (const auto& row : cpu.at("registers")) {
        names.push_back(row.at(0));
        if (row.at(0)==selected) {
            if (hex) value << "0x" << std::hex << std::uppercase;
            value << row.at(1).get<uint32_t>();
        }
    }
    if (value.str().empty() && !names.empty()) {
        selected = names.front();
        if (hex) value << "0x" << std::hex << std::uppercase;
        value << cpu.at("registers").front().at(1).get<uint32_t>();
    }
    return Json::array({
        {{"type","text"},{"text",cpu.at("architecture")}},
        {{"type","select"},{"key","register"},{"label","register"},{"options",names},{"value",selected},{"action","open"}},
        {{"type","text"},{"text",selected+" = "+value.str()}},
        {{"type","text"},{"label","samples"},{"text","#"+std::to_string(samples)}},
        {{"type","button"},{"label","Button.Refresh"},{"action","sample"}},
        {{"type","button"},{"label","Web.Reset"},{"action","reset"}}
    });
}
}
