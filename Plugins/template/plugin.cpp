#include "Instance.hpp"

namespace plugin {
Json invoke(Host host,std::string_view method,const Json& args) {
    static Json settings;
    Instance instance{host};
    if (method=="init") {
        settings=args;
        return {{"tab",{{"title","name"},{"renderer","divkit"},{"stream",true}}}};
    }
    if (method=="shutdown") return nullptr;
    if (method=="action" && args.at("action")=="open") {
        return {{"document",instance.card()},
                {"stream",{{"key","cpu"},{"hz",settings.at("rate")}}},
                {"variables",{{"scale",settings.at("scale")}}}};
    }
    if (method=="sample") {
        auto cpu=instance.cpu();
        auto label=settings.at("prefix").get<std::string>()+cpu.architecture;
        if (settings.at("showCount")==true) label+=" ("+std::to_string(cpu.registers.size())+")";
        return {{"label",label},{"ink",settings.at("color")=="green"?"#176D61":"#214D86"}};
    }
    throw std::invalid_argument("Unknown CPU badge operation");
}
}
