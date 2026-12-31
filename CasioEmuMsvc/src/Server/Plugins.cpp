#include "Platform/Log.hpp"
#include "Plugins.hpp"
#ifdef __ANDROID__
#include "Platform/AndroidPlatform.hpp"
#endif
#include "PluginSettings.hpp"
#include "Core/DebugEventBus.hpp"
#include <fstream>
#include <iostream>
#include <regex>
#include <condition_variable>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace casioemu::server {
namespace fs = std::filesystem;
using J = nlohmann::json;

static unsigned listenerPort(const J& item) {
    if (!item.contains("listener")) return 0;
    return item.at("settings").at(item.at("listener").at("portSetting").get<std::string>());
}

struct Plugins::Module {
    // A host operation such as raise_interrupt can synchronously emit an event.
    std::recursive_mutex lock;
    DebugEventBus* events;
    std::vector<DebugConnection> hooks;
    bool dispatching=false;
    J manifest, tab, lastSample;
    std::string lastKey;
    uint32_t interval=0;
    uint64_t nextTick=0;
    struct ServiceTimer {
        std::condition_variable_any wake;
        std::thread thread;
        std::string failure;
    };
    std::unique_ptr<ServiceTimer> timer;
    Plugins& owner;
    void fault(const char* stage,const std::exception& e) {
        auto id=manifest.at("id").get<std::string>();
        auto message=std::string(stage)+": "+e.what();
        logger::Warn("Plugin","%s: %s",id.c_str(),message.c_str());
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

    J schedule(const J& ms, std::string_view caller) {
        if (!events && !(owner.scope=="service" && (caller=="init" || caller=="tick")))
            throw std::invalid_argument("Service timers must be scheduled from init or tick");
        if (!ms.is_number_unsigned() || ms>60000) throw std::invalid_argument("Invalid tick interval");
        interval=ms.get<uint32_t>();
        nextTick=0;
        return nullptr;
    }

    struct CallContext { Module& module; const Request& handler; std::string_view caller; };

    static const char* callback(void* context, const char* method, const char* args) {
        if (std::string_view(method)=="stream.v1") return R"({"result":true})";
        return stream(context,method,args,nullptr);
    }

    static const char* stream(void* context, const char* method, const char* args, const CE_Stream* io) {
        auto& [self,handler,caller] = *static_cast<CallContext*>(context);
        try {
            auto result = std::string_view(method)=="card"
                ? J::parse(std::ifstream(self.directory/"card.json"))
                : std::string_view(method)=="locales" ? self.manifest.value("locales",J::object())
                : std::string_view(method)=="tick" ? self.schedule(J::parse(args),caller)
                : std::string_view(method)=="hooks" ? self.subscribe(J::parse(args))
                : handler(method,J::parse(args),io);
            self.buffer = J{{"result",std::move(result)}}.dump();
        } catch (const std::exception& e) {
            self.buffer = J{{"error",e.what()}}.dump(-1,' ',false,J::error_handler_t::replace);
        }
        return self.buffer.c_str();
    }

    J call(const char* method, const J& input, const Request* handler=nullptr) {
        std::lock_guard guard(lock);
        CallContext context{*this,handler?*handler:owner.request,method};
        CE_Host host{1,&context,callback,stream};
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
        if (events && result.is_object() && result.value("tick",false)) interval=1;
        if (result.contains("tab")) {
            tab = result.at("tab");
            if (!tab.at("title").is_string() || !tab.at("renderer").is_string()) throw std::runtime_error("Invalid tab");
            tab["id"] = info.at("id");
            if (info.contains("locales")) tab["locales"] = info.at("locales");
        }
        if (owner.scope=="service" && interval) {
            // Serialize with post on this module only. Never keep a borrowed
            // CE_Host between calls or wait for the registry lock on unload.
            timer=std::make_unique<ServiceTimer>();
            timer->thread=std::thread([this] {
                std::unique_lock guard(lock);
                while (interval) {
                    try { call("tick",nullptr); }
                    catch (const std::exception& e) {
                        timer->failure=std::string("tick: ")+e.what();
                        timer->failure.resize(std::min<size_t>(timer->failure.size(),1024));
                        logger::Warn("Plugin","%s: %s",manifest.at("id").get_ref<const std::string&>().c_str(),timer->failure.c_str());
                        interval=0;
                    }
                    if (interval) timer->wake.wait_for(guard,std::chrono::milliseconds(interval),[this]{return !interval;});
                }
            });
        }
    }

    ~Module() {
        if (timer && timer->thread.joinable()) {
            { std::lock_guard guard(lock); interval=0; }
            timer->wake.notify_one();
            timer->thread.join();
        }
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

static bool supportsPlatform(const J& item) {
#if defined(__ANDROID__)
    constexpr std::string_view current="android";
#elif defined(_WIN32)
    constexpr std::string_view current="windows";
#elif defined(__APPLE__)
    constexpr std::string_view current="macos";
#elif defined(__linux__)
    constexpr std::string_view current="linux";
#else
    constexpr std::string_view current="";
#endif
    auto platforms=item.find("platforms");
    if (platforms==item.end() || !platforms->is_array())
        throw std::invalid_argument("platforms must be an array of platform names");
    bool supported=false;
    for (const auto& entry:*platforms) {
        if (!entry.is_string())
            throw std::invalid_argument("platforms must be an array of platform names");
        const auto& name=entry.get_ref<const std::string&>();
        if (name!="windows" && name!="linux" && name!="macos" && name!="android")
            throw std::invalid_argument("Unknown plugin platform: "+name);
        if (name==current) supported=true;
    }
    return supported;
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
            if (!supportsPlatform(item)) continue;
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
            if (item.contains("endpoint") && !item.contains("listener"))
                throw std::runtime_error("Missing listener declaration");
            if (item.contains("listener")) {
                const auto& listener=item.at("listener");
                if (!item.contains("endpoint") || !listener.is_object() || listener.size()!=1)
                    throw std::runtime_error("Invalid listener declaration");
                const auto key=listener.at("portSetting").get<std::string>();
                const auto& field=item.at("schema").at(key);
                if (field.at("type")!="integer" || !field.contains("min") || !field.contains("max") ||
                    field.at("min")<1 || field.at("max")>65535)
                    throw std::runtime_error("Invalid listener port setting");
            }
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

Plugins::Plugins(const char* executable, const char* kind, Request callback, DebugEventBus* events)
#ifdef __ANDROID__
    : root(android::PluginsDirectory()), request(std::move(callback)), scope(kind) {
    (void)executable;
#else
    : root(fs::absolute(executable).parent_path()/"plugins"), request(std::move(callback)), scope(kind) {
#ifdef __APPLE__
    // Install optional plugins beside the signed app bundle.
    const auto exe=fs::absolute(executable);
    if (exe.parent_path().filename()=="MacOS" && exe.parent_path().parent_path().filename()=="Contents") {
        const auto bundle=exe.parent_path().parent_path().parent_path();
        if (bundle.extension()==".app") root=bundle.parent_path()/"plugins";
    }
#endif
#endif
    if (scope=="service") return; // Start it after its owning transport is ready.
    auto items = scan();
    for (auto& [id,item] : items.items())
        if (!item.contains("error") && item.at("scope")==scope && item.at("enabled").get<bool>())
            load(id,item,events);
}

void Plugins::load(const std::string& id,const J& item,DebugEventBus* events) {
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
        logger::Error("Plugin","%s: initialization failed: %s",id.c_str(),e.what());
    }
}

bool Plugins::reloadService(const std::string& id,const std::function<void(unsigned)>& prepare) {
    if (scope!="service") return false;
    std::lock_guard config(configLock);
    const auto items=scan();
    if (!items.contains(id) || items.at(id).contains("error") || items.at(id).at("scope")!="service")
        return false;
    const auto& item=items.at(id);
    const bool enabled=item.at("enabled");
    // Binding can fail. Do it before touching the live module, against the
    // same settings snapshot that will be passed to its initialization.
    prepare(enabled ? listenerPort(item) : 0);
    std::unique_lock guard(moduleLock);
    // ABI v1 modules can keep global state. Never initialize the same DLL
    // twice concurrently or shut down the old settings after the new init.
    auto current=loaded.find(id);
    J previous;
    if (enabled && current!=loaded.end()) previous=current->second->manifest;
    loaded.erase(id);
    failures.erase(id);
    if (enabled) load(id,item,nullptr);
    if (!failures.contains(id)) return true;
    if (!previous.is_null()) {
        auto reason=failures.at(id);
        failures.erase(id);
        load(id,previous,nullptr);
        if (!failures.contains(id))
            throw std::runtime_error(reason+" (previous settings restored)");
        failures[id]=reason+" (restore failed: "+failures.at(id)+")";
    }
    return false;
}

Plugins::~Plugins() = default;

void Plugins::stopServices() {
    std::unique_lock guard(moduleLock);
    if (scope=="service") loaded.clear();
}

J Plugins::list() {
    std::lock_guard guard(configLock);
    auto items = scan();
    std::shared_lock modules(moduleLock);
    J result = J::array();
    for (auto& [id,item] : items.items()) {
        if (!item.contains("error") && item.at("scope")=="service") {
            const auto it = loaded.find(id);
            bool running = it!=loaded.end() && !failures.contains(id);
            bool pending = running ? it->second->manifest!=item : item.at("enabled").get<bool>();
            if (running && it->second->manifest.contains("listener"))
                item["activePort"]=listenerPort(it->second->manifest);
            item["running"] = running;
            item["pending"] = pending;
            if (failures.contains(id)) item["failure"] = failures.at(id);
            if (running && it->second->timer) {
                std::lock_guard guard(it->second->lock);
                const auto& error=it->second->timer->failure;
                if (!error.empty()) {
                    item["running"]=false;
                    item["pending"]=true;
                    item["failure"]=error;
                }
            }
        }
        result.push_back(item);
    }
    return result;
}

bool Plugins::save(const std::string& id, const J& config) {
    std::lock_guard guard(configLock);
    auto items = scan();
    if (!items.contains(id) || items[id].contains("error")) return false;
    if (!settings::valid(config,items.at(id).at("schema"))) return false;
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

J Plugins::tabs() const {
    J result = J::array();
    for (auto& [id,module] : loaded) {
        if (module->tab.is_null()) continue;
        auto tab=module->tab;
        if (failures.contains(id)) tab["failure"]=failures.at(id);
        result.push_back(std::move(tab));
    }
    return result;
}

J Plugins::sample(const std::string& id, const std::string& key, uint64_t now) {
    auto& module = loaded.at(id);
    if (!module->tab.value("stream",false)) throw std::invalid_argument("No plugin stream");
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
        logger::Warn("Plugin","%s: sample: %s",id.c_str(),e.what());
        return {{"$error",e.what()}};
    }
}

J Plugins::action(const std::string& id, const J& input) {
    auto& module = loaded.at(id);
    if (module->tab.is_null() || !input.at("action").is_string()) throw std::runtime_error("Invalid action");
    try {
        if (failures.contains(id)) throw std::runtime_error(failures.at(id));
        return module->call("action",input);
    } catch (const std::exception& e) {
        logger::Warn("Plugin","%s: action: %s",id.c_str(),e.what());
        return {{"error",e.what()}};
    }
}

bool Plugins::endpoint(const std::string& path,unsigned port) const {
    std::shared_lock guard(moduleLock);
    for (const auto& [_,module] : loaded)
        if (module->manifest.value("endpoint","")==path && listenerPort(module->manifest)==port) return true;
    return false;
}

J Plugins::post(const std::string& endpoint,unsigned port,const std::string& body,const Request& handler) {
    std::shared_lock guard(moduleLock);
    for (auto& [_,module] : loaded)
        if (module->manifest.value("endpoint","")==endpoint && listenerPort(module->manifest)==port)
            return module->call("post",body,&handler);
    return {{"status",404}};
}
}
