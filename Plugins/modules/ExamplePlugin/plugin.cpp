#include "Plugin.hpp"
#include <algorithm>
#include <cctype>
#include <sstream>

namespace plugin {
static std::string formatValue(const Json& row,bool hex) {
    std::ostringstream value;
    if (hex) value << "0x" << std::hex << std::uppercase;
    value << row.at(1).get<uint32_t>();
    return value.str();
}

// The editor accepts a list of register names, never executable code.
// The normalized list is the subscription key, private to each view.
static Json monitor(const Json& rows,const std::string& source,bool hex,const Json& time) {
    auto invalid=[&]() -> Json {
        if (!time.is_null()) throw std::invalid_argument("Invalid register list");
        return {{"stream",nullptr},{"variables",{{"watching",false},{"invalid",true}}}};
    };
    std::istringstream lines(source);
    std::string key,output;
    unsigned count=0;
    for (std::string line;std::getline(lines,line);) {
        std::istringstream words(line.substr(0,line.find('#')));
        for (std::string name;words>>name;) {
            for (auto& c:name) c=char(std::toupper(static_cast<unsigned char>(c)));
            auto row=std::find_if(rows.begin(),rows.end(),[&](const auto& r){return r.at(0)==name;});
            if (row==rows.end() || ++count>8 || key.size()+name.size()>63) return invalid();
            if (!key.empty()) key+=' ';
            key+=name;
            if (!time.is_null()) output+="  "+name+"="+formatValue(*row,hex);
        }
    }
    if (!key.empty()) {
        if (!time.is_null()) return {{"output",time.dump()+" ms"+output+"\n"}};
        return {{"stream",{{"hz",4},{"key",key}}},{"variables",{{"watching",true},{"invalid",false}}}};
    }
    return invalid();
}

Json invoke(Host host, std::string_view method, const Json& args) {
    static unsigned samples = 0;
    static bool hex = true;
    static Json card;
    if (method=="init") {
        hex = args.at("hex");
        card = host.request("card");
        return {{"tab",{{"renderer","divkit"},{"title","name"},{"stream",true}}}};
    }
    if (method=="shutdown") return nullptr;
    if (method=="sample")
        return monitor(host.request("cpu").at("registers"),args.at("key"),hex,args.at("now"));
    if (method!="action") throw std::invalid_argument("method");
    const auto& action = args.at("action");
    if (action=="watch")
        return monitor(host.request("cpu").at("registers"),args.at("values").at("source"),hex,nullptr);
    if (action=="stop") return {{"stream",nullptr},{"variables",{{"watching",false}}}};
    if (action=="sample") ++samples;
    else if (action=="reset") samples=0;
    else if (action!="open" && action!="inspect") throw std::invalid_argument("action");

    const auto cpu = host.request("cpu");
    const auto& rows = cpu.at("registers");
    auto selected = args.at("values").value("reg","PC");
    auto row = std::find_if(rows.begin(),rows.end(),[&](const auto& r){return r.at(0)==selected;});
    if (row==rows.end()) row=rows.begin();
    if (row==rows.end()) throw std::runtime_error("No registers");
    Json result={{"variables",{{"reading",formatValue(*row,hex)},{"samples","#"+std::to_string(samples)}}}};
    if (action=="open") {
        auto& options=card.at("templates").at("register_picker").at("options");
        options=Json::array();
        for (const auto& r:rows) options.push_back({{"value",r.at(0)},{"text",r.at(0)}});
        result["variables"]["source"]=row->at(0);
        if (rows.size()>1 && rows[1][0]!=row->at(0)) {
            auto second=rows[1][0].get<std::string>();
            result["variables"]["source"]=row->at(0).get<std::string>()+"\n"+second;
        }
        result["document"]=card;
        result["variables"]["reg"]=row->at(0);
        result["variables"]["arch"]=cpu.at("architecture");
        result["strings"]={{"labelReg","register"},{"labelSamples","samples"},
                           {"labelSample","Button.Refresh"},{"labelReset","Web.Reset"},
                           {"labelWatch","watch"},{"labelStop","CallAnalysis.Stop"},
                           {"labelClear","CallAnalysis.Clear"},{"labelOutput","RopCompiler.OutputTitle"},
                           {"labelList","list"},{"labelInvalid","invalid"}};
    }
    return result;
}
}
