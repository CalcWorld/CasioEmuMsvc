#include "Tools.hpp"
#include "Media.hpp"
#include <algorithm>
#include <cctype>

namespace plugin {
namespace {
bool readOnly=true;
const auto tools=defineTools();

std::string lower(std::string text) {
    for (auto& c:text) c=char(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string target(Host host,const Json& args) {
    if (args.contains("instanceId")) return args.at("instanceId");
    auto instances=host.request("instances").at("instances");
    if (instances.empty()) throw std::invalid_argument("No active instance. Use list_models and launch or start one in the launcher.");
    if (instances.size()!=1) throw std::invalid_argument("Multiple instances. Use list_instances and supply an explicit string instanceId.");
    return instances.at(0).at("id");
}

Json execute(Host host,const std::string& name,const Tool& spec,Json a) {
    if (!a.is_object()) throw std::invalid_argument("Expected an arguments object");
    auto& fields=spec.schema.at("properties");
    for (const auto& key:spec.schema.at("required"))
        if (!a.contains(key.get<std::string>())) throw std::invalid_argument("Missing "+key.get<std::string>());
    for (auto& [key,value]:a.items()) {
        if (!fields.contains(key)) throw std::invalid_argument("Unknown argument: "+key);
        validate(value,fields.at(key),key);
    }
    if (name=="list_instances") return host.request("instances");
    if (name=="list_models") return host.request("models");
    if (name=="launch") return host.request("launch",a);
    const auto id=target(host,a);
    a.erase("instanceId");
    auto request=[&](const char* method,Json args) {
        args["instanceId"]=id;
        return host.request(method,args);
    };
    auto send=[&](Json command) {
        try {
            return request("debug",{{"command",std::move(command)}});
        } catch (const std::runtime_error& e) {
            const std::string reason=e.what();
            if (reason=="running") throw std::runtime_error("Pause the instance first, then retry.");
            if (reason=="idle") throw std::runtime_error("CPU idle. Resume and wake it with press_key before stepping.");
            if (reason=="invalid" && name=="step_out")
                throw std::runtime_error("Pause inside a function with a return address. Check get_stack_frames first.");
            if (reason=="invalid")
                throw std::runtime_error(name+" rejected. Check get_status, get_capabilities and the argument ranges for this model.");
            throw;
        }
    };
    auto tool=[&](const char* op,auto... args) {
        return send({"debug",1,"tool",op,args...});
    };
    const auto address=a.value("address",0u);
    if (name=="stop") return request("stop",{});
    if (name=="pause" || name=="resume") return send({"pause",name=="pause"});
    if (name=="reset") return send({"reset"});
    if (name=="step_into") return send({"debug",1,"step"});
    if (name=="step_over" || name=="step_out") return tool("run",name.substr(5),0);
    if (name=="get_capabilities") return tool("caps");
    if (name=="get_status") {
        auto state=send({"debug",1,"read"});
        state.update(request("display",{{"op","status"}}));
        state["instanceId"]=id;
        state["hardware"]=tool("hardware");
        auto watch=tool("watch");
        state["pc"]=watch.at("pc");
        state["reason"]=watch.at("reason");
        return state;
    }
    if (name=="list_registers" || name=="read_register" || name=="write_register") {
        auto rows=send({"debug",1,"read"}).at("registers");
        if (name=="list_registers") return rows;
        auto key=lower(a.at("name"));
        for (auto& row:rows) {
            if (lower(row.at(0))!=key) continue;
            if (name=="write_register") return send({"debug",1,"write",row.at(0),a.at("value")});
            return {{"value",row.at(1)},{"mask",row.at(2)}};
        }
        throw std::invalid_argument("Unknown register. Use list_registers.");
    }
    if (name=="read_memory") return tool("memory",a.at("space"),address,a.at("length")).at("data").at("bytes");
    if (name=="write_memory") {
        if (a.contains("value")==a.contains("bytes")) throw std::invalid_argument("Supply either value or bytes");
        if (a.contains("value")) return tool("poke",a.at("space"),address,a.at("value"));
        return tool("writeBlock",a.at("space"),address,a.at("bytes"));
    }
    if (name=="read_code") return tool("readCode","Code",address,a.at("count"));
    if (name=="write_code") return tool("writeBlock","Code",address,a.at("bytes"));
    if (name=="disassemble") {
        auto lines=tool("code",address,true,12);
        auto index=lines.at("index").get<unsigned>();
        for (auto& row:lines.at("rows")) {
            if (row.at(0)>=address) break;
            ++index;
        }
        if (index>=lines.at("total").get<unsigned>()) throw std::invalid_argument("Address outside disassembly");
        return tool("code",index,false,a.value("count",32u));
    }
    if (name=="list_breakpoints") return tool("points");
    if (name=="list_execution_breakpoints") return tool("points").at("exec");
    if (name=="list_memory_breakpoints") return tool("points").at("memory");
    if (name=="list_memory_breakpoint_hits") return tool("hits",address,a.at("write"));
    if (name=="add_execution_breakpoint" || name=="remove_execution_breakpoint")
        return tool("exec",address,name.starts_with("remove"),a.value("enabled",true),a.value("skip_count",0u));
    if (name=="add_memory_breakpoint" || name=="remove_memory_breakpoint")
        return tool("break",address,a.at("write"),name.starts_with("remove"),a.value("enabled",true),
            a.value("break_when_hit",true),a.value("compare_data",false),a.value("data",0u),a.value("mask",255u),a.value("skip_count",0u));
    if (name=="clear_execution_breakpoints") return tool("clearPoints","exec");
    if (name=="clear_memory_breakpoints") return tool("clearPoints","memory");
    if (name=="list_variables") return tool("variables");
    if (name=="get_backtrace") return tool("watch");
    if (name=="get_stack_frames") {
        auto watch=tool("watch");
        Json rows=Json::array();
        for (auto& row:watch.at("stack")) {
            Json frame={{"pc",row.at(0)},{"lr",row.at(1)},{"sp",row.at(2)},{"kind",row.at(3)}};
            if (row.size()>=6) {frame["er0"]=row.at(4);frame["er2"]=row.at(5);}
            rows.push_back(frame);
        }
        return rows;
    }
    if (name=="list_labels") {
        auto query=lower(a.value("query",""));
        Json rows=Json::array();
        for (auto& row:tool("labels")) {
            if (lower(row.at(3)).find(query)!=std::string::npos)
                rows.push_back({{"space",row.at(0)},{"address",row.at(1)},{"size",row.at(2)},{"name",row.at(3)}});
            if (rows.size()>=a.value("limit",256u)) break;
        }
        return rows;
    }
    if (name=="list_snapshots") return tool("snapshots");
    if (name=="save_snapshot") return Json{{"id",tool("snapshotSave",a.value("parent_id",0u),a.value("label","MCP Snapshot"))}};
    if (name=="load_snapshot") return tool("snapshotLoad",a.at("id"));
    if (name=="delete_snapshot") return tool("snapshotDelete",a.at("id"));
    if (name=="export_snapshots" || name=="import_snapshots")
        return media::snapshot(host,id,a,name=="import_snapshots");
    if (name=="list_address_locks") return tool("locks");
    if (name=="set_address_lock") return tool("lock",address,a.value("locked",true)?"freeze":"track",a.at("value"));
    if (name=="remove_address_lock") return tool("lock",address,"delete");
    if (name=="clear_address_locks") return tool("clearPoints","locks");
    if (name=="start_call_recording") return tool("callControl","start",a["caller"],a["callee"]);
    if (name=="stop_call_recording") return tool("callControl","stop");
    if (name=="clear_call_recording") return tool("callControl","clear");
    if (name=="list_function_calls") return tool("calls",a["function"],a.value("offset",0u));
    if (name=="set_cycles_per_second") return tool("configure","hz",a.at("cps"));
    if (name=="set_pd_value") return tool("configure","pd",a.at("value"));
    if (name=="raise_interrupt") return tool("configure","irq",a.at("index"));
    if (name=="get_display_settings" || name=="set_display_settings") {
        if (name=="set_display_settings" && a.empty()) throw std::invalid_argument("Supply at least one setting");
        return tool("displaySettings",a);
    }
    if (name=="get_qr_code") {
        auto qr=tool("qr");
        for (auto key:{"data","partial"}) {
            auto data=qr.at(key).at("bytes").get<std::vector<uint8_t>>();
            qr[key]=std::string(data.begin(),data.end());
        }
        qr.erase("history");
        return qr;
    }
    if (name=="hot_reload_rom") return tool("reload");
    if (name=="list_keys") return request("display",{{"op","keys"}});
    if (name=="request_screenshot") return media::capture(host,id,false);
    if (name=="set_recording") {
        if (!a.at("start").get<bool>()) return media::capture(host,id,true);
        return request("display",{{"op","record"},{"start",true}});
    }
    if (name=="keyboard_code" || name=="keyboard_key" || name=="keyboard_release_all" || name=="press_key") {
        a["op"]=name=="press_key"?"tap":name=="keyboard_release_all"?"release":"hold";
        return request("keyboard",a);
    }
    throw std::invalid_argument("Unknown tool");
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
                {"instructions","Use list_instances first. If none are running use list_models then launch when available. Pass the exact string instanceId when more than one is running. Use get_capabilities and list_keys before memory or keyboard operations."},
                {"serverInfo",{{"name","CasioEmu"},{"version","1.1.0"}}}};
    } else if (method=="ping") result=Json::object();
    else if (method=="tools/list") {
        auto list=Json::array();
        for (auto& [name,tool]:tools)
            if (!readOnly || !tool.writes)
                list.push_back({{"name",name},{"description",tool.description},{"inputSchema",tool.schema},
                                {"annotations",{{"readOnlyHint",!tool.writes}}}});
        result={{"tools",list}};
    } else if (method=="tools/call") {
        auto& params=req["params"];
        if (!params.is_object() || !params["name"].is_string()) return error(-32602,"Missing name");
        auto it=tools.find(params["name"].get<std::string>());
        if (it==tools.end() || (readOnly && it->second.writes)) return error(-32602,"Unknown tool");
        try {
            auto value=execute(host,it->first,it->second,params.value("arguments",Json::object()));
            Json content=Json::array();
            if (it->first=="request_screenshot") {
                content.push_back({{"type","image"},{"mimeType","image/png"},{"data",value.at("png")}});
                value.erase("png");
            }
            content.push_back({{"type","text"},{"text",value.dump()}});
            result={{"content",std::move(content)},{"isError",false},
                    {"structuredContent",value.is_object()?value:Json{{"result",value}}}};
        } catch (const std::exception& e) {
            result={{"content",Json::array({{{"type","text"},{"text",it->first+": "+e.what()}}})},{"isError",true}};
        }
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
