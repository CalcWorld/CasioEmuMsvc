#include "Plugins.hpp"
#include "PluginSettings.hpp"
#include "Core/DebugEventBus.hpp"
#include <fstream>
#include <iostream>
#include <regex>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace casioemu::server {
namespace fs = std::filesystem;
using J = nlohmann::json;

struct Plugins::Module {
    // A host operation such as raise_interrupt can synchronously emit an event.
    std::recursive_mutex lock;
    DebugEventBus* events;
    std::vector<DebugConnection> hooks;
    bool dispatching=false;
    J manifest, tab, lastSample;
    std::string lastKey;
    bool localOnly=false;
    uint32_t interval=0;
    uint64_t nextTick=0;
    Plugins& owner;
    void fault(const char* stage,const std::exception& e) {
        auto id=manifest.at("id").get<std::string>();
        auto message=std::string(stage)+": "+e.what();
        std::cerr << id << ": " << message << '\n';
        hooks.clear();
        interval=0;
        owner.failures[id]=message.substr(0,1024);
        owner.reportPending=true;
    }
    fs::path directory;
    CE_Entry entry = nullptr;
    std::string buffer;
#ifdef _WIN32
    HMODULE library = nullptr;
#else
    void* library = nullptr;
#endif
    Module(Plugins& parent, DebugEventBus* events) : events(events), owner(parent) {}

    J event(const char* name, J args) {
        if (dispatching) return nullptr;
        dispatching=true;
        J result;
        try { result=call("event",{{"event",name},{"args",std::move(args)}}); }
        catch (const std::exception& e) { fault("event",e); }
        dispatching=false;
        return result;
    }

    J subscribe(const J& names) {
        if (!events || !names.is_array()) throw std::invalid_argument("Expected instance hooks");
        std::vector<DebugConnection> next;
        auto& bus=*events;
        for (const auto& spec:names) {
            const auto& name=spec.is_string()?spec:spec.at("name");
            uint32_t start=0,end=0x1000000;
            if (!spec.is_string()) {
                if ((name!="instruction" && name!="memory_read" && name!="memory_write") ||
                    !spec.at("start").is_number_unsigned() || !spec.at("end").is_number_unsigned() ||
                    spec.at("start")>=spec.at("end") || spec.at("end")>end)
                    throw std::invalid_argument("Invalid hook range");
                start=spec.at("start");
                end=spec.at("end");
            }
            if (name=="instruction") {
                auto instruction=[this,start,end](InstructionEventArgs& e) {
                    if (e.pc_before<start || e.pc_before>=end) return;
                    auto r=event("instruction",{e.pc_before,e.pc_after});
                    if (r.contains("should_break") && r["should_break"]==true) e.should_break=true;
                };
                next.push_back(bus.instruction.Subscribe([instruction](CPU&,auto& e){instruction(e);}));
                next.push_back(bus.eps_instruction.Subscribe(instruction));
            } else if (name=="call" || name=="return") {
                const bool call=name=="call";
                auto function=[this,call](const FunctionEventArgs& e) {
                    event(call?"call":"return",{e.pc,e.lr});
                };
                auto standalone=[function](const StandaloneFunctionEventArgs& e){function(e.function);};
                next.push_back((call?bus.call:bus.returned).Subscribe([function](CPU&,const auto& e){function(e);}));
                next.push_back((call?bus.eps_call:bus.eps_returned).Subscribe(standalone));
                next.push_back((call?bus.t4x_call:bus.t4x_returned).Subscribe(standalone));
            } else if (name=="memory_read" || name=="memory_write") {
                const bool read=name=="memory_read";
                auto memory=[this,read,start,end](MemoryEventArgs& e) {
                    if (e.offset<start || e.offset>=end) return;
                    auto r=event(read?"memory_read":"memory_write",{e.offset,e.value});
                    if (!r.contains("handled") || r["handled"]!=true) return;
                    if (read && r.contains("value") && r["value"].is_number_unsigned() && r["value"]<=255)
                        e.value=r["value"].get<uint8_t>();
                    e.handled=true;
                };
                next.push_back((read?bus.read:bus.write).Subscribe([memory](MMU&,auto& e){memory(e);}));
                next.push_back((read?bus.eps_read:bus.eps_write).Subscribe(memory));
            } else if (name=="brk" || name=="interrupt") {
                const bool brk=name=="brk";
                auto interrupt=[this,brk](Chipset&,InterruptEventArgs& e) {
                    auto r=event(brk?"brk":"interrupt",{e.index});
                    if (r.contains("handled") && r["handled"]==true) e.handled=true;
                };
                next.push_back((brk?bus.breakpoint:bus.interrupt).Subscribe(interrupt));
                if (!brk) next.push_back(bus.eps_interrupt.Subscribe(interrupt));
            } else if (name=="reset") {
                next.push_back(bus.reset.Subscribe([this](Chipset&){event("reset",J::array());}));
            } else throw std::invalid_argument("Unknown hook");
        }
        hooks.swap(next);
        return nullptr;
    }

    J schedule(const J& ms) {
        if (!events || !ms.is_number_unsigned() || ms>60000) throw std::invalid_argument("Invalid tick interval");
        interval=ms.get<uint32_t>();
        nextTick=0;
        return nullptr;
    }

    static const char* callback(void* context, const char* method, const char* args) {
        if (std::string_view(method)=="stream.v1") return R"({"result":true})";
        return stream(context,method,args,nullptr);
    }

    static const char* stream(void* context, const char* method, const char* args, const CE_Stream* io) {
        auto& self = *static_cast<Module*>(context);
        try {
            auto result = std::string_view(method)=="card"
                ? J::parse(std::ifstream(self.directory/"card.json"))
                : std::string_view(method)=="tick" ? self.schedule(J::parse(args))
                : std::string_view(method)=="hooks" ? self.subscribe(J::parse(args))
                : self.owner.request(method,J::parse(args),io);
            self.buffer = J{{"result",std::move(result)}}.dump();
        } catch (const std::exception& e) {
            self.buffer = J{{"error",e.what()}}.dump(-1,' ',false,J::error_handler_t::replace);
        }
        return self.buffer.c_str();
    }

    J call(const char* method, const J& input) {
        std::lock_guard guard(lock);
        CE_Host host{1,this,callback,stream};
        auto result = entry(&host,method,input.dump().c_str());
        if (!result) throw std::runtime_error("Plugin call failed");
        auto reply=J::parse(result);
        if (reply.contains("$error")) throw std::runtime_error(reply.at("$error").get<std::string>());
        return reply;
    }

    void load(const fs::path& file, const J& info) {
        manifest = info;
        directory = file.parent_path();
#ifdef _WIN32
        library = LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (library) entry = reinterpret_cast<CE_Entry>(GetProcAddress(library,"casio_plugin_v1"));
#else
        library = dlopen(file.c_str(),RTLD_NOW | RTLD_LOCAL);
        if (library) entry = reinterpret_cast<CE_Entry>(dlsym(library,"casio_plugin_v1"));
#endif
        if (!entry) throw std::runtime_error("Cannot load plugin or resolve casio_plugin_v1");
        auto result = call("init",info.at("settings"));
        localOnly=result.is_object() && result.value("localOnly",false);
        if (result.is_object() && result.value("tick",false)) interval=1;
        if (result.contains("tab")) {
            tab = result.at("tab");
            if (!tab.at("title").is_string() || !tab.at("renderer").is_string()) throw std::runtime_error("Invalid tab");
            tab["id"] = info.at("id");
            if (info.contains("locales")) tab["locales"] = info.at("locales");
        }
    }

    ~Module() {
        if (entry) try { call("shutdown",nullptr); } catch (...) {}
#ifdef _WIN32
        if (library) FreeLibrary(library);
#else
        if (library) dlclose(library);
#endif
    }
};

static fs::path configFile(const std::string& id) {
    return fs::path("config")/"plugins"/(id+".json");
}

J Plugins::scan() const {
    J items = J::object();
    static const std::regex identifier("[a-zA-Z][a-zA-Z0-9_-]{0,39}");
    std::error_code ec;
    for (fs::directory_iterator it(root,ec),end; !ec && it!=end; it.increment(ec)) {
        const auto& dir = it->path();
        auto name = dir.filename().u8string();
        std::string id(name.begin(),name.end());
        if (!std::regex_match(id,identifier)) continue;
        try {
            if (!fs::is_directory(dir)) continue;
            auto item = J::parse(std::ifstream(dir/"plugin.json"));
            if (item.at("id")!=id || item.at("abi")!=1 ||
                (item.at("scope")!="service" && item.at("scope")!="instance") ||
                !item.at("version").is_string() || !item.at("author").is_string() ||
                !item.at("description").is_string() ||
                !item.at("enabled").is_boolean())
                throw std::runtime_error("Invalid manifest");
            settings::normalize(item);
            if (item.contains("locales")) {
                const auto& locales = item.at("locales");
                if (!locales.is_object()) throw std::runtime_error("Invalid locales");
                for (const auto& dict : locales) {
                    if (!dict.is_object()) throw std::runtime_error("Invalid locale dictionary");
                    for (const auto& value : dict)
                        if (!value.is_string()) throw std::runtime_error("Invalid translation");
                }
            }
            if (item.contains("endpoint") && (item.at("scope")!="service" ||
                !std::regex_match(item.at("endpoint").get<std::string>(),identifier)))
                throw std::runtime_error("Invalid endpoint");
            auto path = configFile(id);
            if (fs::exists(path)) {
                auto config = J::parse(std::ifstream(path));
                settings::restore(item,config);
            }
            items[id] = std::move(item);
        } catch (const std::exception& e) {
            items[id] = {{"id",id},{"error",e.what()}};
        }
    }
    return items;
}

Plugins::Plugins(const char* executable, const char* scope, Request callback, DebugEventBus* events)
    : root(fs::absolute(executable).parent_path()/"plugins"), request(std::move(callback)) {
    auto items = scan();
    for (auto& [id,item] : items.items()) {
        if (item.contains("error") || item.at("scope")!=scope || !item.at("enabled").get<bool>()) continue;
        try {
#ifdef _WIN32
            auto file = root/id/(id+".dll");
#else
            auto file = root/id/(id+".so");
#endif
            if (item.contains("endpoint"))
                for (auto& [_,module] : loaded)
                    if (module->manifest.value("endpoint","")==item.at("endpoint").get<std::string>())
                        throw std::runtime_error("Duplicate endpoint");
            auto module = std::make_unique<Module>(*this,events);
            module->load(file,item);
            loaded.emplace(id,std::move(module));
        } catch (const std::exception& e) {
            reportPending=true;
            failures[id] = e.what();
            std::cerr << id << ": " << e.what() << '\n';
        }
    }
}
Plugins::~Plugins() = default;

J Plugins::list() {
    std::lock_guard guard(configLock);
    auto items = scan();
    J result = J::array();
    for (auto& [id,item] : items.items()) {
        if (!item.contains("error") && item.at("scope")=="service") {
            const auto it = loaded.find(id);
            bool running = it!=loaded.end();
            bool pending = running ? it->second->manifest!=item : item.at("enabled").get<bool>();
            item["running"] = running;
            item["pending"] = pending;
            if (failures.contains(id)) item["failure"] = failures.at(id);
        }
        result.push_back(item);
    }
    return result;
}

bool Plugins::save(const std::string& id, const J& config) {
    std::lock_guard guard(configLock);
    auto items = scan();
    if (!items.contains(id) || items[id].contains("error") || !settings::valid(config,items[id]["schema"])) return false;
    auto path = configFile(id);
    fs::create_directories(path.parent_path());
    auto temp = path;
    temp += ".tmp";
    std::ofstream out(temp);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << config.dump();
    out.close();
    fs::rename(temp,path);
    return true;
}

bool Plugins::hasHooks() const {
    for (const auto& [_,module]:loaded) if (!module->hooks.empty()) return true;
    return false;
}

J Plugins::takeFailures() {
    if (!reportPending) return nullptr;
    reportPending=false;
    return J(failures);
}

void Plugins::tick(uint64_t now) {
    for (auto& [_,module] : loaded) if (module->interval && now>=module->nextTick) {
        module->nextTick=now+module->interval;
        try { module->call("tick",nullptr); }
        catch (const std::exception& e) { module->fault("tick",e); }
    }
}

J Plugins::tabs(bool direct) const {
    J result = J::array();
    for (auto& [id,module] : loaded) {
        if ((!direct && module->localOnly) || module->tab.is_null()) continue;
        auto tab=module->tab;
        if (direct && failures.contains(id)) tab["failure"]=failures.at(id);
        result.push_back(std::move(tab));
    }
    return result;
}

J Plugins::sample(const std::string& id, const std::string& key, uint64_t now, bool direct) {
    auto& module = loaded.at(id);
    if ((!direct && module->localOnly) || !module->tab.value("stream",false)) throw std::invalid_argument("No plugin stream");
    try {
        if (failures.contains(id)) throw std::runtime_error(failures.at(id));
        auto variables = module->call("sample",{{"key",key},{"now",now}});
        if (variables.is_null() && module->lastKey==key && module->lastSample.is_object())
            return module->lastSample;
        if (!variables.is_object()) throw std::runtime_error("Invalid plugin sample");
        module->lastKey=key;
        module->lastSample=variables;
        return variables;
    } catch (const std::exception& e) {
        // The key is supplied by one subscriber. A bad key must not stop other clients.
        std::cerr << id << ": sample: " << e.what() << '\n';
        return {{"$error",direct?e.what():"Plugin unavailable"}};
    }
}

J Plugins::action(const std::string& id, const J& input, bool direct) {
    auto& module = loaded.at(id);
    if ((!direct && module->localOnly) || module->tab.is_null() || !input.at("action").is_string()) throw std::runtime_error("Invalid action");
    try {
        if (failures.contains(id)) throw std::runtime_error(failures.at(id));
        return module->call("action",input);
    } catch (const std::exception& e) {
        std::cerr << id << ": action: " << e.what() << '\n';
        return {{"error",direct?e.what():"Plugin unavailable"}};
    }
}

std::vector<std::string> Plugins::endpoints() const {
    std::vector<std::string> paths;
    for (auto& [_,module] : loaded)
        if (module->manifest.contains("endpoint")) paths.push_back(module->manifest.at("endpoint"));
    return paths;
}

J Plugins::post(const std::string& endpoint, const std::string& body) {
    for (auto& [_,module] : loaded)
        if (module->manifest.value("endpoint","")==endpoint)
            return module->call("post",body);
    return {{"status",404}};
}
}
