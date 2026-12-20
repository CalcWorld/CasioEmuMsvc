#include "Plugin.hpp"
#include <map>

namespace plugin {
namespace {
bool readOnly = true;
struct Tool {
    const char* description;
    bool writes = false;
    std::vector<std::string> fields = {"instanceId"};
};
const std::map<std::string,Tool> tools = {
    {"list_instances",{"List running emulator instances and their string IDs.",false,{}}},
    {"list_models",{"List local models and their string IDs.",false,{}}},
    {"launch",{"Launch or reuse a local model.",true,{"modelId"}}},
    {"stop",{"Stop an emulator instance.",true}},
    {"get_status",{"Read pause state, CPU architecture and registers."}},
    {"pause",{"Pause emulation.",true}},
    {"resume",{"Resume emulation.",true}},
    {"reset",{"Reset the emulator.",true}},
    {"step_into",{"Step one instruction while paused.",true}},
    {"step_over",{"Step over the current call while paused.",true}},
    {"step_out",{"Run until the current function returns.",true}},
    {"list_registers",{"Read CPU registers as [name,value,mask] rows."}},
    {"read_register",{"Read one CPU register.",false,{"instanceId","name"}}},
    {"write_register",{"Set one register while paused.",true,{"instanceId","name","value"}}},
    {"get_capabilities",{"Read debugger capabilities and available memory spaces."}},
    {"read_memory",{"Read up to 4096 cells at an absolute address in a named space.",false,{"instanceId","space","address","length"}}},
    {"write_memory",{"Write one cell at an absolute address in a named space.",true,{"instanceId","space","address","value"}}},
    {"disassemble",{"Read disassembly around a code address.",false,{"instanceId","address"}}},
    {"list_breakpoints",{"List execution and memory breakpoints."}},
    {"add_execution_breakpoint",{"Set an execution breakpoint.",true,{"instanceId","address"}}},
    {"remove_execution_breakpoint",{"Remove an execution breakpoint.",true,{"instanceId","address"}}},
    {"list_variables",{"Read calculator variables when supported."}},
    {"get_backtrace",{"Read the debugger watch and stack information."}}
};

Json schema(const Tool& tool) {
    Json properties=Json::object();
    for (auto& field:tool.fields) {
        if (field=="length" || field=="address" || field=="value")
            properties[field]={{"type","integer"},{"minimum",field=="length"?1:0},{"maximum",field=="length"?4096u:UINT32_MAX}};
        else properties[field]={{"type","string"},{"minLength",1}};
    }
    return {{"type","object"},{"properties",properties},{"required",tool.fields},{"additionalProperties",false}};
}

Json execute(Host host,const std::string& name,const Tool& tool,const Json& args) {
    if (!args.is_object() || args.size()!=tool.fields.size()) throw std::invalid_argument("Invalid arguments");
    auto fields=schema(tool).at("properties");
    for (auto& [key,field]:fields.items()) {
        auto& value=args.at(key);
        if (field.at("type")=="integer" ?
            (!value.is_number_unsigned() || value<field.at("minimum") || value>field.at("maximum")) :
            (!value.is_string() || value=="")) throw std::invalid_argument("Invalid "+key);
    }
    if (name=="list_instances") return host.request("instances");
    if (name=="list_models") return host.request("models");
    if (name=="launch" || name=="stop") return host.request(name.c_str(),args);
    auto send=[&](Json command) {
        return host.request("debug",{{"instanceId",args.at("instanceId")},{"command",command}});
    };
    if (name=="pause" || name=="resume") return send({"pause",name=="pause"});
    if (name=="reset") return send({"reset"});
    if (name=="step_into") return send({"debug",1,"step"});
    if (name=="step_over" || name=="step_out") return send({"debug",1,"tool","run",name.substr(5),0});
    if (name=="write_register") return send({"debug",1,"write",args.at("name"),args.at("value")});
    if (name=="get_capabilities") return send({"debug",1,"tool","caps"});
    if (name=="read_memory") return send({"debug",1,"tool","memory",args.at("space"),args.at("address"),args.at("length")}).at("data").at("bytes");
    if (name=="write_memory") return send({"debug",1,"tool","poke",args.at("space"),args.at("address"),args.at("value")});
    if (name=="disassemble") return send({"debug",1,"tool","code",args.at("address"),true,32});
    if (name=="list_breakpoints") return send({"debug",1,"tool","points"});
    if (name=="add_execution_breakpoint" || name=="remove_execution_breakpoint")
        return send({"debug",1,"tool","exec",args.at("address"),name.starts_with("remove"),true,0});
    if (name=="list_variables") return send({"debug",1,"tool","variables"});
    if (name=="get_backtrace") return send({"debug",1,"tool","watch"});
    auto state=send({"debug",1,"read"});
    if (name=="get_status") return state;
    if (name=="list_registers") return state.at("registers");
    for (const auto& row:state.at("registers"))
        if (row.at(0)==args.at("name")) return {{"value",row.at(1)},{"mask",row.at(2)}};
    throw std::invalid_argument("Unknown register");
}

Json rpc(Host host,const std::string& body) {
    auto req=Json::parse(body,nullptr,false);
    Json reply={{"jsonrpc","2.0"},{"id",nullptr}};
    auto error=[&](int code,const char* message) -> Json {
        reply.erase("result");
        reply["error"]={{"code",code},{"message",message}};
        return {{"status",code==-32700 || code==-32600?400:200},{"body",reply}};
    };
    if (req.is_discarded()) return error(-32700,"Parse error");
    if (!req.is_object() || req["jsonrpc"]!="2.0" || !req["method"].is_string())
        return error(-32600,"Invalid request");
    if (!req.contains("id")) return {{"status",202}};
    if (!req["id"].is_string() && !req["id"].is_number_integer()) return error(-32600,"Invalid ID");
    reply["id"]=req["id"];
    const auto& method=req["method"];
    auto& result=reply["result"];
    if (method=="initialize") {
        auto version=req["params"].is_object()?req["params"]["protocolVersion"]:Json();
        if (version!="2025-03-26" && version!="2025-06-18") version="2025-11-25";
        result={{"protocolVersion",version},{"capabilities",{{"tools",Json::object()}}},
                {"serverInfo",{{"name","CasioEmu"},{"version","1.0.0"}}}};
    } else if (method=="ping") result=Json::object();
    else if (method=="tools/list") {
        auto list=Json::array();
        for (auto& [name,tool]:tools)
            if (!readOnly || !tool.writes)
                list.push_back({{"name",name},{"description",tool.description},{"inputSchema",schema(tool)},
                                {"annotations",{{"readOnlyHint",!tool.writes}}}});
        result={{"tools",list}};
    } else if (method=="tools/call") {
        auto& params=req["params"];
        if (!params.is_object() || !params["name"].is_string()) return error(-32602,"Missing name");
        auto it=tools.find(params["name"].get<std::string>());
        if (it==tools.end() || (readOnly && it->second.writes)) return error(-32602,"Unknown tool");
        std::string text;
        bool failed=false;
        try { text=execute(host,it->first,it->second,params.value("arguments",Json::object())).dump(); }
        catch (const std::exception& e) { text=e.what(); failed=true; }
        result={{"content",Json::array({{{"type","text"},{"text",text}}})},{"isError",failed}};
    } else return error(-32601,"Method not found");
    return {{"status",200},{"body",reply}};
}
}

Json invoke(Host host,std::string_view method,const Json& args) {
    if (method=="init") readOnly=args.at("readOnly");
    if (method=="post") return rpc(host,args.get_ref<const std::string&>());
    return nullptr;
}
}
