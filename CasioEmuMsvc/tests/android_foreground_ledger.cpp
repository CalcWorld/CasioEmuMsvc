// Exercise only the Android-conditional ownership logic in the actual runtime
// headers. This synthetic host test is not a replacement for on-device IPC.
#include "Server/ModelCatalog.hpp"
#include <iostream>
using namespace casioemu::server;
static constexpr int code=17;
static void send(casioemu::net::Session& session,const Json& value) {
    auto data=Json::to_msgpack(value);
    if(!session.message(std::string_view(reinterpret_cast<const char*>(data.data()),data.size())))
        throw std::runtime_error("Fixture command rejected");
}
int main() {
    bool ok=true;
    {
        InstanceSlots slots{1};
        auto instance=std::make_shared<Instance>();instance->validKeys.insert(code);slots.check(instance);
        auto channel=instance->client([]{});
        send(channel,{wire::key,unsigned(code),true});
        if(instance->owners.at(code)!=1)return 2;
        send(channel,{wire::reset});
        slots.setForeground(false);
        const auto count=instance->owners.find(code);
        if(count!=instance->owners.end() && count->second!=0) {
            std::cerr<<"FAIL reset->background corrupted owners to "<<count->second<<"\n";ok=false;
        } else std::cout<<"PASS reset->background cleared ledger\n";
        slots.setForeground(true);
        channel.disconnect();
    }
    {
        InstanceSlots slots{1};
        auto instance=std::make_shared<Instance>();instance->validKeys.insert(code);slots.check(instance);
        auto channel=instance->client([]{});
        slots.setForeground(false);
        send(channel,{wire::key,unsigned(code),true});
        const bool recorded=instance->owners.contains(code)&&instance->owners.at(code)!=0;
        slots.setForeground(true);
        auto before=instance->commands.size();
        send(channel,{wire::key,unsigned(code),true});
        if(recorded || instance->commands.size()!=before+1) {
            std::cerr<<"FAIL late background down recorded="<<recorded<<" next foreground down queued="<<(instance->commands.size()!=before)<<"\n";ok=false;
        } else std::cout<<"PASS ignored stale background down, next foreground down queued\n";
        channel.disconnect();
    }
    return ok?0:1;
}
