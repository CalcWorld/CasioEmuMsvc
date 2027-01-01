#pragma once
#include "Plugin.hpp"
#include "DebugConstraints.hpp"
#include <map>
#include <cmath>

namespace plugin {
struct Tool {
    std::string description;
    bool writes;
    Json schema;
};

inline std::map<std::string,Tool> defineTools() {
    using namespace casioemu::debug_constraints;
    std::map<std::string,Tool> tools;
    auto integer=[](uint32_t max,uint32_t min=0)->Json {
        return {{"type","integer"},{"minimum",min},{"maximum",max}};
    };
    const Json flag={{"type","boolean"}},str={{"type","string"},{"minLength",1},{"maxLength",512}};
    const auto address=integer(0xffffff),byte=integer(255),number=integer(UINT32_MAX);
    const Json bytes={{"type","array"},{"items",byte},{"minItems",1},{"maxItems",8192}};
    auto add=[&](const char* name,const char* description,bool writes=false,Json props=Json::object(),
                 std::vector<std::string> required={},bool instance=true) {
        if (instance) props["instanceId"]={{"type","string"},{"minLength",1},{"maxLength",20},
            {"description","String ID from list_instances. May be omitted only with one active instance."}};
        tools.emplace(name,Tool{description,writes,{{"type","object"},{"properties",props},
            {"required",required},{"additionalProperties",false}}});
    };
    add("list_instances","List active calculators with string IDs, names and state.",false,Json::object(),{},false);
    add("list_models","List local calculator models with string model IDs and state.",false,Json::object(),{},false);
    add("launch","Launch or reuse a local model from list_models. Returns active instances.",true,{{"modelId",str}},{"modelId"},false);
    add("stop","Stop an instance. Temporary debug state will be lost.",true);
    add("get_status","Read model, architecture, pause state, PC, registers, clock, LCD and recording status.");
    add("get_capabilities","Discover memory spaces [name,base,size,bits,mapped], architecture, canonical code-to-image ranges, instruction unit, limits and model features.");
    add("pause","Pause CPU execution.",true);
    add("resume","Continue CPU execution.",true);
    add("reset","Reset the calculator and release held keys.",true);
    add("step_into","Execute one instruction while paused. An idle CPU may require input.",true);
    add("step_over","Step over a call while paused.",true);
    add("step_out","Run to function return while paused.",true);
    add("list_registers","Read register rows [name,value,mask].");
    add("read_register","Read a CPU register by name (case insensitive).",false,{{"name",str}},{"name"});
    add("write_register","Write a register while paused. Use the mask from list_registers.",true,
        {{"name",str},{"value",number}},{"name","value"});
    add("read_memory","Read cells at an absolute address in a named space. Use get_capabilities for ranges.",false,
        {{"space",str},{"address",address},{"length",integer(4096,1)}},{"space","address","length"});
    add("write_memory","Supply exactly one of value or bytes to write at an absolute address. Use the space's cell width. A failed write may be partial.",true,
        {{"space",str},{"address",address},{"value",byte},{"bytes",bytes}},{"space","address"});
    add("read_code","Read logical 16-bit instruction words from a byte address rounded down to even.",false,
        {{"address",address},{"count",integer(4096,1)}},{"address","count"});
    add("write_code","Write logical code bytes, low byte first. Addresses are byte offsets on every CPU. Pause first.",true,
        {{"address",address},{"bytes",bytes}},{"address","bytes"});
    add("disassemble","Disassemble at an instruction address in the debugger's native unit. Default 32 lines.",false,
        {{"address",address},{"count",integer(512,1)}},{"address"});
    add("list_breakpoints","List all execution and memory breakpoints and the stack comparison.");
    add("list_execution_breakpoints","List [address,enabled,skip_count,hit_count] rows.");
    add("add_execution_breakpoint","Set an execution breakpoint. Enabled by default.",true,
        {{"address",address},{"enabled",flag},{"skip_count",number}},{"address"});
    add("remove_execution_breakpoint","Remove one execution breakpoint.",true,{{"address",address}},{"address"});
    add("clear_execution_breakpoints","Clear all execution breakpoints.",true);
    add("list_memory_breakpoints","List [address,write,enabled,break_when_hit,compare_data,data,mask,skip_count,hit_count].");
    add("list_memory_breakpoint_hits","Read recorded accesses for a memory breakpoint. write=false selects reads.",false,
        {{"address",address},{"write",flag}},{"address","write"});
    add("add_memory_breakpoint","Set a read or write breakpoint. Set break_when_hit=false for monitoring only.",true,
        {{"address",address},{"write",flag},{"enabled",flag},{"break_when_hit",flag},{"compare_data",flag},
         {"data",byte},{"mask",byte},{"skip_count",number}},{"address","write"});
    add("remove_memory_breakpoint","Remove a memory read or write breakpoint.",true,
        {{"address",address},{"write",flag}},{"address","write"});
    add("clear_memory_breakpoints","Clear memory breakpoints and monitors.",true);
    add("get_backtrace","Read CPU execution state, stop reason and call stack.");
    add("get_stack_frames","Read structured debugger frames with PC, LR and SP.");
    add("list_labels","Search code, RAM and SFR labels by substring. Default limit 256.",false,
        {{"query",{{"type","string"},{"maxLength",256}}},{"limit",integer(10000,1)}});
    add("list_variables","Read calculator variables and their decoded values.");
    add("list_snapshots","List snapshots [id,parent,label,timestamp,rawBytes,compressedBytes,previewBytes].");
    add("save_snapshot","Save the current state. Omit parent_id to create a root node.",true,
        {{"parent_id",number},{"label",str}});
    add("load_snapshot","Restore a saved snapshot by ID.",true,{{"id",integer(UINT32_MAX,1)}},{"id"});
    add("delete_snapshot","Delete a snapshot and its descendants.",true,{{"id",integer(UINT32_MAX,1)}},{"id"});
    add("export_snapshots","Export to a new simple ASCII filename ending in .snapshot under server mcp/. Omit id for all.",true,
        {{"path",str},{"id",number},{"subtree",flag}},{"path"});
    add("import_snapshots","Merge snapshots from a simple .snapshot filename under server mcp/.",true,{{"path",str}},{"path"});
    add("list_address_locks","List watched addresses as [address,value,locked].");
    add("set_address_lock","Freeze an address at value or set locked=false to watch only.",true,
        {{"address",address},{"value",byte},{"locked",flag}},{"address","value"});
    add("remove_address_lock","Remove one watch or lock.",true,{{"address",address}},{"address"});
    add("clear_address_locks","Remove all watches and locks.",true);
    add("start_call_recording","Start recording calls with optional caller and callee filters.",true,{{"caller",address},{"callee",address}});
    add("stop_call_recording","Stop recording function calls.",true);
    add("clear_call_recording","Clear recorded function calls.",true);
    add("list_function_calls","Read up to 256 function groups or calls for one function. Use offset for pagination.",false,
        {{"function",address},{"offset",address}});
    add("set_cycles_per_second","Set CPU clock rate in Hz.",true,{{"cps",integer(clockHz.max,clockHz.min)}},{"cps"});
    add("set_pd_value","Set the hardware PD byte on supported models.",true,{{"value",integer(pd.max,pd.min)}},{"value"});
    add("get_display_settings","Read display, fading, residual and audio parameters.");
    add("set_display_settings","Update one or more display parameters on nX models.",true,
        {{"flashing_threshold",integer(threshold.max,threshold.min)},{"buffer_select",integer(buffer.max,buffer.min)},
         {"flashing_brightness",{{"type","number"},{"minimum",brightness.min},{"maximum",brightness.max}}},
         {"fading_enabled",flag},{"fading_coefficient",{{"type","number"},{"minimum",0},{"maximum",1}}},
         {"residual_enabled",flag},{"residual_alpha_scale",{{"type","number"},{"minimum",0},{"maximum",8}}},
         {"audio_enabled",flag}});
    add("get_qr_code","Read current calculator QR data, version and multi-page progress.");
    add("raise_interrupt","Raise a manual maskable interrupt on supported models.",true,{{"index",integer(irq.max,irq.min)}},{"index"});
    add("list_keys","List valid model key codes and keyboard bindings. Use code with press_key or keyboard_code.");
    add("press_key","Tap one key, including release. Use list_keys to find its code.",true,{{"code",byte}},{"code"});
    add("keyboard_key","Hold or release a key by matrix coordinates.",true,
        {{"ki",integer(7)},{"ko",integer(15)},{"pressed",flag}},{"ki","ko","pressed"});
    add("keyboard_code","Hold or release a model key by its numeric code.",true,{{"code",byte},{"pressed",flag}},{"code","pressed"});
    add("keyboard_release_all","Release all keys held by the service plugin without releasing browser keys.",true);
    add("request_screenshot","Return an LCD pixel PNG and separate status indicator alpha values.");
    add("set_recording","Start or stop LCD recording. Stop writes APNG under server mcp/. Capped at 3600 changed frames or 32 MiB.",true,
        {{"start",flag}},{"start"});
    add("hot_reload_rom","Reload the configured local ROM and reset the CPU.",true);
    return tools;
}

inline void validate(const Json& value,const Json& spec,const std::string& key) {
    auto invalid=[&]{throw std::invalid_argument("Invalid "+key+". Check the tool input schema.");};
    const auto& type=spec.at("type");
    if (type=="boolean") {if (!value.is_boolean()) invalid();}
    else if (type=="string") {
        if (!value.is_string() || value.get_ref<const std::string&>().size()<spec.value("minLength",0u) ||
            value.get_ref<const std::string&>().size()>spec.at("maxLength").get<size_t>()) invalid();
    } else if (type=="array") {
        if (!value.is_array() || value.size()<spec.at("minItems").get<size_t>() || value.size()>spec.at("maxItems").get<size_t>()) invalid();
        for (auto& v:value) validate(v,spec.at("items"),key);
    } else if (!value.is_number() || (type=="integer" && !value.is_number_unsigned()) ||
               value<spec.at("minimum") || value>spec.at("maximum")) invalid();
}
}
