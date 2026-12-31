#include "Instance.hpp"

namespace plugin {
Json invoke(Host host,std::string_view method,const Json& args) {
    static int count=0;
    static bool service=false;
    if (method=="init" && args.value("timer",false)) {
        service=true;
        host.request("tick",10);
        return nullptr;
    }
    if (service && method=="tick") return host.request("activity");
    if (service && method=="shutdown") return host.request("stopped");
    if (method=="init") return {{"tab",{{"renderer","divkit"},{"title","Probe"},{"stream",true}}}};
    if (method=="sample") {
        if (args.at("key")!="ok") throw std::invalid_argument("Bad key");
        return {{"value",1}};
    }
    if (method=="action") {
        if (args.at("action")=="fail") throw std::runtime_error("Recoverable");
        host.request("hooks",Json::array({
            {{"name","instruction"},{"start",16},{"end",17}},
            {{"name","memory_read"},{"start",32},{"end",34}}
        }));
        Instance{host}.schedule(10);
    }
    if (method=="tick") {
        if (++count==2) throw std::runtime_error("Tick failure");
    }
    if (method=="event") {
        if (args.at("event")=="memory_read") return {{"handled",true},{"value",42}};
        return {{"should_break",true}};
    }
    return nullptr;
}
}
