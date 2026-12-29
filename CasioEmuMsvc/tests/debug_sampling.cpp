// NativeCore integration test. Generate a fresh synthetic model with
// debugger_parity_fixtures.py and link against the normal CasioEmuNativeCore
// and asmjit archives using the same include paths as Server/Worker.cpp.
#include "API/NativeSession.hpp"
#include "ModelConfig.h"
#include "Server/Subscriptions.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace casioemu;
using J=nlohmann::json;
static void require(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
static J variablesReference(Emulator& emu) {
    const auto table=ReadDebugVariables(emu);
    auto part=[](const DebugVariablePart& p){return J::array({p.address,p.value,p.hex});};
    J rows=J::array();
    for(const auto& r:table.rows)rows.push_back({r.name,part(r.real),r.imaginary?part(*r.imaginary):J(nullptr)});
    return {{"complex",table.complex},{"rows",rows}};
}

int main(int argc,char** argv) try {
    require(argc==2,"supply one generated model directory");
    ModelInfo model{};std::string error;
    require(LoadModelInfoFromFolder(argv[1],model,nullptr,&error,false),"fixture config");
    NativeSession core(model,argv[1],{},Emulator::Storage::Host);
    core.pause(true);
    auto& emu=core.emulator();auto& chip=emu.chipset;
    auto ask=[&](J command){return core.tools.request(command);};
    const auto caps=ask({"debug",1,"tool","caps",1});
    // Compare block responses against the previous scalar access path, not
    // against another block response. Clip at real space ends and include odd
    // ePS ROM/Flash offsets, MMIO/RAM boundary, and TI nibble/DRAM regions.
    for(auto& space:DebugMemorySpaces(emu)) {
        if(!space.size)continue;
        for(auto offset:{size_t(0),(std::min)(size_t(1),space.size-1),
                         (std::min)(size_t(125),space.size-1),space.size-1}){
            const auto at=space.base+offset,count=(std::min)(size_t(4096),space.size-offset);
            const auto page=ask({"debug",1,"tool","memory",space.name,uint32_t(at),uint32_t(count),1});
            const auto& bytes=page.at("data").get_binary();
            require(bytes.size()==count,"clipped block size");
            for(size_t i=0;i<count;++i){
                const auto address=at+i;
                uint8_t expected;
                if(space.mapped)expected=PeekDebugByte(chip,address);
                else if(auto* e=chip.epscpu)
                    expected=std::string_view(space.name)=="VRam"?e->ReadLcdMemory(address):PeekEpsCodeByte(*e,address);
                else if(auto* t=chip.t4x)expected=t->ReadCodeByte(unsigned(address));
                else expected=(std::string_view(space.name)=="Rom"?chip.rom_data:chip.flash_data).at(address);
                require(bytes[i]==expected,"scalar/block byte mismatch");
            }
        }
    }
    if(chip.epscpu){
        auto* e=chip.epscpu;
        const auto before=e->DebugSnapshot();
        std::vector<uint8_t> block(128);
        e->ReadDebugMemoryBlock(0x40,block); // crosses SFR into RAM
        for(size_t i=0;i<block.size();++i)require(block[i]==e->ReadDebugMemory(uint32_t(0x40+i)),"ePS MMIO parity");
        const auto after=e->DebugSnapshot();
        require(before.registers==after.registers&&before.wbk_registers==after.wbk_registers&&
                before.stack==after.stack&&before.program_counter==after.program_counter&&before.stack_pointer==after.stack_pointer,
                "debug peek changed ePS registers/POSTID/stack");
        const auto bitmap=PeekDebugBitmap(emu,0xffff0,64);
        for(size_t i=0;i<bitmap.size();++i)require(bitmap[i]==PeekDebugByte(chip,(0xffff0+i)&kBitmapAddressMask),"wrap bitmap parity");
    }
    if(chip.t4x){
        const auto full=chip.t4x->Snapshot();
        const auto debug=chip.t4x->DebugSnapshot();
        require(full.reg==debug.reg&&full.pc==debug.pc&&full.cycles==debug.cycles&&
                full.instructions==debug.instructions&&full.pending==debug.pending&&full.halted==debug.halted,
                "TI lightweight debug snapshot differs from complete State");
        std::vector<uint8_t> data(0x1200);
        chip.t4x->ReadDebugMemoryBlock(0,data);
        for(size_t i=0;i<data.size();++i)require(data[i]==chip.t4x->ReadDebugMemory(unsigned(i)),"TI holes/nibbles parity");
    }
    if(caps.at("variables").get<bool>()) {
        const J query={"debug",1,"tool","variables",1};
        auto original=variablesReference(emu);
        require(ask(query)==original&&ask(query)==original,"stable variables parity");
        const auto at=original.at("rows").at(0).at(1).at(0).get<uint32_t>();
        const auto byte=PeekDebugByte(chip,at);
        require(EditDebugByte(chip,at,uint8_t(byte^1)),"fixture variable writable");
        require(ask(query)==variablesReference(emu),"changed variable cache stale");
        require(EditDebugByte(chip,at,byte),"restore fixture variable");
        require(ask(query)==variablesReference(emu)&&ask(query)==original,"restored variable cache stale");
    }
    // The raw per-pass snapshot gives the same results as independent reads.
    const J watch={"debug",1,"tool","watch",1};
    DebugSample sample(chip);
    require(server::wire::registerRows(core.debugger.snapshot(&sample).registers)==
            server::wire::registerRows(core.debugger.snapshot().registers),"CPU snapshot parity");
    require(core.tools.request(watch,&sample)==ask(watch),"Watch snapshot parity");

    // A plugin can issue its normal host operations in a sampling pass. The
    // next Watch must observe that mutation, not the earlier CPU sample.
    if(chip.epscpu||chip.t4x){
        const auto before=ask(watch).at("pc").get<uint32_t>();
        const auto after=before==0x20?0x22u:0x20u;
        struct MutatingPlugin {
            NativeSession& core;unsigned pc;
            J sample(const J&,const J&){require(core.debugger.write("PC",pc),"plugin PC write");return J::object({{"ok",true}});}
            J sample(const J& a,const J& b,uint64_t){return sample(a,b);}
        } plugin{core,after};
        Subscriptions streams;
        streams.configure({"subscribe",0,1,60,"cpu",1});
        streams.configure({"subscribe",1,1,60,"plugin","fixture","sample",1});
        streams.configure({"subscribe",2,1,60,"watch",1});
        bool gotWatch=false;
        require(streams.publish(core,plugin,100,[&](uint64_t,uint8_t slot,const J& packet){
            if(slot==2){gotWatch=true;require(packet.at(5).at("pc")==after,"plugin mutation hidden by stale shared snapshot");}
            return true;
        }),"publish failed");
        require(gotWatch,"missing Watch update");
        require(core.debugger.write("PC",before),"restore PC");
    }
    // Two readers share one cache while alive. A directed detach retires its
    // ownership, but cannot prematurely evict a surviving GUI owner.
    const auto code=[&](uint64_t owner){return ask({"debug",1,"tool","code",0u,false,8u,owner});};
    const auto first=code(101);
    require(first==code(102),"shared code cache content");
    core.detach(102);
    require(!core.tools.releaseCode(102),"detached owner retained");
    require(core.tools.releaseCode(101),"last GUI owner could not free code");
    require(first==code(103),"initial rebuild changed disassembly");
    core.detach(103);
    require(first==code(104),"rapid RPC lost identical cached page");
    core.detach(104);
    std::this_thread::sleep_for(std::chrono::milliseconds(1600));
    core.tools.finishBatch(); // orphan cache expires on the real worker clock
    require(first==code(105)&&core.tools.releaseCode(105),"post-idle rebuild/retirement failed");
    std::cout<<"PASS hardware "<<model.hardware_id<<" memory, variable/snapshot parity, plugin ordering and code lifecycle\n";
    return 0;
} catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
