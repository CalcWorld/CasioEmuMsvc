#include "Server/Plugins.hpp"
#include "Core/DebugEventBus.hpp"
#include <fstream>
#include <atomic>
#include <thread>
#include <stdexcept>

using namespace casioemu;
using J=nlohmann::json;
namespace fs=std::filesystem;
#define CHECK(test) do { if (!(test)) throw std::runtime_error(#test); } while (false)

int main(int, char** argv) {
    // Private CTest working directory. No ROM, UI or installed user settings.
    auto executable=fs::absolute(argv[0]);
    fs::create_directories("test-data/config/plugins");
    fs::current_path("test-data");
    std::ofstream("config/plugins/CpuBadge.json")
        << R"({"enabled":true,"settings":{"prefix":"saved","rate":22,"color":"red","showCount":"bad","obsolete":0}})";
    auto missing=executable.parent_path()/"plugins"/"Missing";
    fs::create_directories(missing);
    std::ofstream(missing/"plugin.json")
        << R"({"id":"Missing","abi":1,"author":"Test","description":"","version":"1","enabled":true,"scope":"instance","settings":{},"platforms":["windows","linux","macos","android"]})";
    const auto pluginRoot=executable.parent_path()/"plugins";
    const auto probe=J::parse(std::ifstream(pluginRoot/"Probe"/"plugin.json"));
#ifdef _WIN32
    const std::string extension=".dll";
#else
    const std::string extension=".so";
#endif
    const auto probeFile=pluginRoot/"Probe"/("Probe"+extension);
    auto stageProbe=[&](const auto& root,const std::string& id,J manifest) {
        manifest["id"]=id;
        const auto path=root/id;
        fs::create_directories(path);
        fs::copy_file(probeFile,path/(id+extension),fs::copy_options::overwrite_existing);
        std::ofstream(path/"plugin.json")<<manifest.dump();
    };
    auto invalid=probe;
    invalid.erase("platforms");
    stageProbe(pluginRoot,"PlatformMissing",invalid);
    invalid["android"]=true;
    stageProbe(pluginRoot,"PlatformLegacy",invalid);
    invalid=probe;
    invalid["platforms"]="android";
    stageProbe(pluginRoot,"PlatformShape",invalid);
    invalid["platforms"]=J::array({"windows","linux","macos",1});
    stageProbe(pluginRoot,"PlatformType",invalid);
    invalid["platforms"]=J::array({"windows","linux","macos","Android"});
    stageProbe(pluginRoot,"PlatformUnknown",invalid);
    invalid["platforms"]=J::array({"windows","linux","macos",std::string("linux\0",6)});
    stageProbe(pluginRoot,"PlatformNul",invalid);
    invalid["platforms"]=J::array({"android"});
    stageProbe(pluginRoot,"PlatformForeign",invalid);
    auto listener=probe;
    listener["id"]="PlatformListener";
    listener["scope"]="service";
    listener["enabled"]=false;
    listener["endpoint"]="test";
    listener["listener"]={{"portSetting","listenPort"}};
    listener["settings"]={{"readOnly",true},{"listenPort",{{"type","integer"},{"default",8796},{"min",1},{"max",65535}}}};
    fs::create_directories(pluginRoot/"PlatformListener");
    std::ofstream(pluginRoot/"PlatformListener"/"plugin.json")<<listener.dump();

    auto timer=probe;
    timer["scope"]="service";
    timer["settings"]={{"timer",true}};
    stageProbe(pluginRoot,"TimerProbe",timer);
    {
        std::atomic<int> ticks=0,stops=0;
        server::Plugins service(executable.string().c_str(),"service",[&](const auto& method,const auto&,const auto*)->J {
            if (method=="stopped") ++stops;
            if (method=="activity" && ++ticks==2) throw std::runtime_error("timer failure");
            return nullptr;
        });
        auto reload=[&]{CHECK(service.reloadService("TimerProbe",[](unsigned port){CHECK(port==0);}));};
        reload();
        auto waitFor=[&](int count) {
            for (int i=0;i<200 && ticks<count;++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            CHECK(ticks>=count);
        };
        waitFor(2);
        bool reported=false;
        for (const auto& item:service.list()) if (item.at("id")=="TimerProbe")
            reported=item.at("failure")=="tick: timer failure" && !item.at("running").get<bool>();
        CHECK(reported && ticks==2);
        reload();
        waitFor(3);
        service.stopServices();
        int finalCount=ticks;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        CHECK(ticks==finalCount && stops==2);
    }

#ifdef __APPLE__
    // Optional plugins live beside the signed .app. A native executable outside
    // a bundle still uses its own directory, as in the rest of this SDK test.
    const auto app=fs::current_path()/"bundle-test"/"Test.app";
    fs::create_directories(app/"Contents"/"MacOS");
    stageProbe(app/"Contents"/"MacOS"/"plugins","EmbeddedProbe",probe);
    stageProbe(app.parent_path()/"plugins","SidecarProbe",probe);
    {
        server::Plugins bundled((app/"Contents"/"MacOS"/"Test").string().c_str(),"instance",
            [](const auto&,const auto&,const auto*)->J {return nullptr;});
        CHECK(bundled.tabs().size()==1);
        CHECK(bundled.tabs().at(0).at("id")=="SidecarProbe");
        CHECK(bundled.list().size()==1);
    }
#endif
    DebugEventBus bus;
    server::Plugins plugins(executable.string().c_str(),"instance",[](const auto&,const auto&,const auto*)->J {
        return {{"architecture","TestCPU"},{"paused",false},{"registers",J::array()}};
    },&bus);
    CHECK(plugins.takeFailures().contains("Missing"));
    CHECK(plugins.tabs().size()==2);
    auto items=plugins.list();
    J manifests=J::object();
    for (const auto& entry:items) manifests[entry.at("id").get<std::string>()]=entry;
    for (const char* id:{"PlatformMissing","PlatformLegacy","PlatformShape","PlatformType","PlatformUnknown","PlatformNul"}) {
        CHECK(manifests.contains(id) && manifests.at(id).contains("error"));
        CHECK(!plugins.save(id,{{"enabled",true},{"settings",J::object()}}));
    }
    CHECK(!manifests.contains("PlatformForeign"));
    CHECK(!plugins.save("PlatformForeign",{{"enabled",true},{"settings",J::object()}}));
    auto saved=J{{"enabled",false},{"settings",{{"readOnly",true}}}};
    CHECK(!plugins.save("PlatformListener",saved));
    saved["settings"]["listenPort"]=8796;
    CHECK(plugins.save("PlatformListener",saved));
    auto item=manifests.at("CpuBadge");
    CHECK(item["id"]=="CpuBadge" && item["enabled"]==true);
    auto values=item.at("settings");
    CHECK(values.size()==5 && values["prefix"]=="saved" && values["rate"]==2);
    CHECK(values["scale"]==1.0 && values["showCount"]==true && values["color"]=="green");
    CHECK(plugins.sample("CpuBadge","cpu",0)["label"]=="savedTestCPU (0)");
    J config={{"enabled",true},{"settings",values}};
    CHECK(plugins.save("CpuBadge",config));
    config["settings"]["rate"]=1.25;
    CHECK(!plugins.save("CpuBadge",config));
    config["settings"]["rate"]=1;
    config["settings"]["color"]="red";
    CHECK(!plugins.save("CpuBadge",config));
    CHECK(plugins.action("Probe",{{"action","fail"}})["error"]=="Recoverable");
    plugins.tick(1);
    plugins.action("Probe",{{"action","watch"}});
    for (unsigned pc:{15,16,17}) {
        InstructionEventArgs e{pc,pc+1};
        bus.eps_instruction.Emit(e);
        CHECK(e.should_break==(pc==16));
    }
    CHECK(plugins.sample("Probe","bad",0).contains("$error"));
    CHECK(plugins.sample("Probe","ok",0).at("value")==1);
    for (unsigned addr:{31,32,33,34}) {
        MemoryEventArgs e{addr,false,0};
        bus.eps_read.Emit(e);
        CHECK(e.handled==(addr>=32 && addr<34));
        CHECK(e.value==(e.handled?42:0));
    }
    plugins.tick(10);
    plugins.tick(19);
    CHECK(plugins.takeFailures().is_null());
    plugins.tick(20);
    CHECK(plugins.takeFailures().at("Probe")=="tick: Tick failure");
    CHECK(!plugins.hasHooks());
    plugins.tick(30);
    CHECK(plugins.takeFailures().is_null());
}
