#include "Server/Plugins.hpp"
#include "Core/DebugEventBus.hpp"
#include <fstream>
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
        << R"({"id":"Missing","abi":1,"author":"Test","description":"","version":"1","enabled":true,"scope":"instance","settings":{}})";
    DebugEventBus bus;
    server::Plugins plugins(executable.string().c_str(),"instance",[](const auto&,const auto&,const auto*)->J {
        return {{"architecture","TestCPU"},{"paused",false},{"registers",J::array()}};
    },&bus);
    CHECK(plugins.takeFailures().contains("Missing"));
    CHECK(plugins.tabs(true).size()==2 && plugins.tabs(false).size()==1);
    auto items=plugins.list();
    auto item=items.at(0);
    CHECK(item["id"]=="CpuBadge" && item["enabled"]==true);
    auto values=item.at("settings");
    CHECK(values.size()==5 && values["prefix"]=="saved" && values["rate"]==2);
    CHECK(values["scale"]==1.0 && values["showCount"]==true && values["color"]=="green");
    CHECK(plugins.sample("CpuBadge","cpu",0,true)["label"]=="savedTestCPU (0)");
    J config={{"enabled",true},{"settings",values}};
    CHECK(plugins.save("CpuBadge",config));
    config["settings"]["rate"]=1.25;
    CHECK(!plugins.save("CpuBadge",config));
    config["settings"]["rate"]=1;
    config["settings"]["color"]="red";
    CHECK(!plugins.save("CpuBadge",config));
    CHECK(plugins.action("Probe",{{"action","fail"}},true)["error"]=="Recoverable");
    plugins.tick(1);
    plugins.action("Probe",{{"action","watch"}},true);
    for (unsigned pc:{15,16,17}) {
        InstructionEventArgs e{pc,pc+1};
        bus.eps_instruction.Emit(e);
        CHECK(e.should_break==(pc==16));
    }
    CHECK(plugins.sample("Probe","bad",0,true).contains("$error"));
    CHECK(plugins.sample("Probe","ok",0,true).at("value")==1);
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
