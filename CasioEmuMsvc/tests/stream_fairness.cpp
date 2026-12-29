// Compile with: c++ -std=c++20 -I CasioEmuMsvc/src CasioEmuMsvc/tests/stream_fairness.cpp -pthread
#include "Server/Instance.hpp"
#include <iostream>
#include <future>
#include <stdexcept>

using namespace casioemu::server;
using casioemu::net::Packet;
static void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
static std::string key(unsigned id,unsigned tick) { return std::to_string(id)+":"+std::to_string(tick); }
static void publish(Instance& worker,Instance::Replies& r,unsigned tick) {
    worker.latest=std::make_shared<const std::string>(key(wire::slots,tick));
    for(unsigned id=0;id<wire::slots;++id) r.updates[uint8_t(id)]=key(id,tick);
}
static void send(casioemu::net::Session& client,const Json& value) {
    auto bytes=Json::to_msgpack(value);
    require(client.message({reinterpret_cast<const char*>(bytes.data()),bytes.size()}),"command rejected");
}
// A service RPC's host reply channel is temporary; its worker ownership
// must be retired exactly once, including an invalid reply. Snapshot transfers
// deliberately have a longer-lived owner which sends its own final detach.
static void transactionDetach(bool malformed,bool transfer) {
    auto worker=std::make_shared<Instance>();
    auto reply=std::async(std::launch::async,[&]{
        return worker->transact({wire::debug,1u,"tool","code",0u,false,8u},transfer?7:0);
    });
    uint64_t id=0;
    {
        std::unique_lock lock(worker->mutex);
        require(worker->changed.wait_for(lock,std::chrono::seconds(2),[&]{return !worker->commands.empty();}),"no service request");
        auto command=Json::from_msgpack(worker->commands.front());
        worker->commands.pop_front();
        id=command.back().get<uint64_t>();
        require(id==(transfer?7u:1u),"wrong service channel");
        auto& channel=worker->channels.at(id);
        if(malformed) channel.packets.emplace_back(1,char(0xc1));
        else {
            const auto data=Json::to_msgpack(Json::array({"reply"}));
            channel.packets.emplace_back(reinterpret_cast<const char*>(data.data()),data.size());
        }
        channel.wake();
    }
    bool failed=false;try {require(reply.get()==Json::array({"reply"}),"wrong service reply");}
    catch(const nlohmann::json::parse_error&){failed=true;}
    require(failed==malformed,"service reply error semantics changed");
    std::lock_guard lock(worker->mutex);
    require(worker->channels.empty(),"host service channel leaked");
    require(worker->commands.size()==(transfer?0u:1u),"worker service channel not detached exactly once");
    if(!transfer)require(Json::from_msgpack(worker->commands.front())==Json::array({wire::detach,id}),"wrong worker detach");
}
int main() try {
    transactionDetach(false,false);
    transactionDetach(true,false);
    transactionDetach(false,true);
    transactionDetach(true,true);
    std::cout<<"PASS service RPC lifecycle success/failure, transfer ownership retained\n";
    auto instance=std::make_shared<Instance>();
    auto client=instance->client([]{});
    auto& r=instance->channels.at(1);
    require(!client.next(),"no data before describe");
    instance->hello="hello"; publish(*instance,r,0);
    require(*client.next()=="hello","describe must precede live traffic");
    // Saturate both LCD and *every* slot with newer samples before each credit.
    // No queued duplicate snapshots: each source has exactly one pending value.
    for(unsigned cycle=0;cycle<4;++cycle) {
        std::set<unsigned> seen;
        for(unsigned i=0;i<=wire::slots;++i) {
            const unsigned tick=cycle*(wire::slots+1)+i+1;
            publish(*instance,r,tick);
            auto packet=client.next();
            require(!!packet,"pending live data missing");
            const auto id=unsigned(std::stoul(*packet));
            require(id<=wire::slots && seen.insert(id).second,"live source starved by continuously fresh LCD or low-slot updates");
            require(*packet==key(id,tick),"delivered stale rather than coalesced latest sample");
            require(r.updates.size()<=wire::slots,"updates were queued");
        }
        require(seen.size()==wire::slots+1,"not every live source delivered per round");
    }
    std::cout<<"PASS saturated LCD + 32 slots: all sources served once per round, latest coalesced\n";
    r.updates.clear();r.sent=instance->latest;
    require(!client.next(),"repeated unchanged LCD");
    for(unsigned tick=1;tick<=8;++tick) {
        r.updates[0]=key(0,tick);r.updates[31]=key(31,tick);
        auto packet=client.next();
        require(*packet==key(0,tick)||*packet==key(31,tick),"sparse sources missing");
        if(tick%2==1) {
            auto first=packet;
            r.updates[0]=key(0,tick+1);r.updates[31]=key(31,tick+1);
            auto next=client.next();
            require(std::stoul(*first)!=std::stoul(*next),"lower slot starved upper when LCD absent");
        }
    }
    // Existing directed replies must retain FIFO priority and request credits.
    r.updates.clear();publish(*instance,r,1000);
    send(client,{wire::debug,1u,"read"});
    send(client,{wire::debug,2u,"read"});
    r.packets.emplace_back("reply-1");r.packets.emplace_back("reply-2");
    require(*client.next()=="reply-1" && r.outstanding==1,"first directed reply lost or reordered");
    require(*client.next()=="reply-2" && r.outstanding==0,"second directed reply lost or reordered");
    require(!!client.next(),"live traffic stalled after replies");
    r.updates[9]="old-generation";
    send(client,{wire::subscribe,9u,2u,30u,"position"});
    require(!r.updates.contains(9),"subscription replacement retained stale sample");
    r.updates[9]="old-slot";
    send(client,{wire::unsubscribe,9u});
    require(!r.updates.contains(9),"unsubscribe retained pending sample");
    auto peer=instance->client([]{});
    require(*peer.next()=="hello","fresh peer describe missing");
    require(*peer.next()==*instance->latest,"fresh peer did not receive current LCD");
    peer.disconnect();
    instance->stop();
    auto closed=client.next();
    require(closed&&closed->empty(),"closure must preempt buffered data");
    client.disconnect();
    std::cout<<"PASS sparse subscriptions, directed FIFO/credits, generation reset, peer and stop\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n';return 1;
}
