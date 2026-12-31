#include "Plugin.h"
#include <discord_rpc.h>
#include <json.hpp>
#include <fstream>
#include <stdexcept>

using Json=nlohmann::json;
#define CHECK(test) do { if (!(test)) throw std::runtime_error(#test); } while (false)
extern "C" const char* casio_plugin_v1(const CE_Host*,const char*,const char*);

static Json activity=Json::array();
static Json locales;
static std::string locale="en_US";
static std::string details;
static int updates,interval;
static int64_t start;
static bool validApp,repository,cleared,flushed,closed;

void Discord_Initialize(const char* id,DiscordEventHandlers* handlers,int registration,const char*) {
    validApp=id && std::string_view(id)=="1494244788055179344" && !registration;
    handlers->ready(nullptr);
}
void Discord_UpdatePresence(const DiscordRichPresence* value) {
    ++updates;
    details=value->details;
    start=value->startTimestamp;
    repository=value->button1Label && value->button1Url &&
        std::string_view(value->button1Url)=="https://github.com/telecomadm1145/CasioEmuMsvc";
}
void Discord_ClearPresence() { cleared=true; }
void Discord_UpdateConnection() { if (cleared) flushed=true; }
void Discord_RunCallbacks() {}
void Discord_Shutdown() { closed=flushed; }

static const char* request(void*,const char* method,const char* args) {
    static std::string reply;
    if (std::string_view(method)=="tick") {
        interval=Json::parse(args).get<int>();
        return R"({"result":null})";
    }
    if (std::string_view(method)=="locales") {
        if (locales.is_null()) return R"({"error":"unsupported"})";
        reply=Json{{"result",locales}}.dump();
        return reply.c_str();
    }
    if (std::string_view(method)=="locale") {
        reply=Json{{"result",locale}}.dump();
        return reply.c_str();
    }
    CHECK(std::string_view(method)=="activity");
    reply=Json{{"result",activity}}.dump();
    return reply.c_str();
}
static void call(const char* method,const Json& args=nullptr) {
    CE_Host host{1,nullptr,request,nullptr};
    const auto* result=casio_plugin_v1(&host,method,args.dump().c_str());
    CHECK(result && Json::parse(result).is_null());
}
int main(int argc,char** argv) {
    CHECK(argc==2);
    locales=Json::parse(std::ifstream(argv[1])).at("locales");
    for (const auto& dict:locales) CHECK(!dict.at("choosingModel").get<std::string>().empty());
    call("init",{{"showModelName",true},{"showElapsedTime",true},{"showRepository",true}});
    CHECK(validApp && interval==1000);
    call("tick");
    CHECK(details=="Choosing a model..." && start>0 && repository);
    const auto idleStart=start;
    locale="zh_CN";
    call("tick");
    CHECK(details=="正在选择机型..." && start==idleStart);
    locale="xx_XX";
    call("tick");
    CHECK(details=="Choosing a model..." && start==idleStart);
    activity.push_back({{"name","fixture-browser"},{"startedAt",42}});
    call("tick");
    call("tick");
    CHECK(details=="Model: fixture-browser" && start==42 && updates==4);
    activity.push_back({{"name","second"},{"startedAt",55}});
    call("tick");
    CHECK(details=="Running 2 calculators" && start==42);
    activity.erase(0);
    call("tick");
    CHECK(details=="Model: second" && start==55);
    activity[0]["name"]=std::string(120,'x')+"机型";
    call("tick");
    CHECK(details=="Model: "+std::string(120,'x')+"机型");
    call("shutdown");
    CHECK(closed);
    call("init",{{"showModelName",false},{"showElapsedTime",false},{"showRepository",false}});
    call("tick");
    CHECK(details=="Using CasioEmu" && !start && !repository);
    call("shutdown");
    locales=nullptr;
    activity=Json::array();
    call("init",{{"showModelName",true},{"showElapsedTime",true},{"showRepository",true}});
    call("tick");
    CHECK(details=="Choosing a model...");
    call("shutdown");
}
