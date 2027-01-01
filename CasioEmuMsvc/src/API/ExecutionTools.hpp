#pragma once
#include "DebugConstraints.hpp"
#include "Chipset/CodeAddressMap.hpp"
#include "CpuDebugger.hpp"
#include "CallRecorder.hpp"
#include "DebugMemory.hpp"
#include "DebugStack.hpp"
#include <array>
#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>

namespace casioemu {

enum class DebugRun { StepInto, StepOver, StepOut, RunTo, FreeRun, Continue };
struct NxMemoryHit {
	uint32_t pc, address, lr;
	bool write;
	uint8_t value;
	uint64_t count;
	std::string stack;
	std::vector<DebugRegister> registers;
};
struct DebugAddressWatch { uint32_t address; uint8_t value; bool locked; };
enum class DebugWatchAction { Add, Track, Delete, Freeze, Write };

class DebugExecution {
	Emulator& emu;
	Chipset& chip;
	CallRecorder calls;
	bool traceEnabled=false;
	unsigned traceCapacity=1024;
	std::map<uint32_t,ExecutionBreakpoint> execution;
	std::map<std::pair<uint32_t,bool>,MemoryBreakpoint> memory;
	std::map<uint32_t,int> watches; // -1 means follow the absolute debugger peek
	std::deque<NxMemoryHit> history;
	std::optional<uint32_t> until;
	uint32_t target=0;
	uint8_t compare=0;
	bool pendingMemory=false, ignoreExecution=false;
	size_t recent=0;
	uint64_t memoryVersion=0;
	std::string_view reason;
	std::array<DebugConnection,6> connections;
    std::array<bool,3> hooked{};

	template<class F> decltype(auto) Other(F&& f) const {
		if (chip.t4x) return f(*chip.t4x);
		return f(*chip.epscpu);
	}
	bool Matches(uint32_t value) const {
		switch(compare) {
		case 1: return value == target;
		case 2: return value != target;
		case 3: return value > target;
		case 4: return value < target;
		case 5: return value >= target;
		case 6: return value <= target;
		default: return false;
		}
	}
	void ApplyWatch(MemoryEventArgs& ev) {
		auto it=watches.find(ev.offset);
		if (it!=watches.end() && it->second>=0) {
			ev.handled=true;
			ev.value=uint8_t(it->second);
		}
	}
	void MemoryAccess(MemoryEventArgs& ev,bool write) {
		auto it=memory.find({ev.offset,write});
		if (it!=memory.end() && it->second.enabled) {
			auto& bp=it->second;
			if (++bp.hit_count>bp.skip_count) {
				pendingMemory|=bp.break_when_hit;
				if (history.size()>=512) history.pop_front();
				++recent;
				history.push_back({(uint32_t(chip.cpu.reg_csr.raw)<<16)|chip.cpu.reg_pc.raw,ev.offset,
					(uint32_t(chip.cpu.reg_lcsr.raw)<<16)|chip.cpu.reg_lr.raw,write,ev.value,bp.hit_count,
					chip.cpu.GetBacktrace().substr(0,4096),CpuDebugger(emu).SnapshotWhileStopped().registers});
			}
		}
		ApplyWatch(ev);
	}
	void Instruction(InstructionEventArgs& ev) {
        const bool hadRecent=recent!=0;
		for (size_t i=0;i<recent && i<history.size();++i) history[history.size()-1-i].pc=ev.pc_before;
		recent=0;
		if (pendingMemory) reason="memory";
		else if (Matches(chip.cpu.reg_sp.raw)) reason="register";
		else if (until==ev.pc_after) reason="step";
		else {
			auto it=execution.find(ev.pc_after);
			if (ignoreExecution || it==execution.end() || !it->second.enabled ||
				++it->second.hit_count<=it->second.skip_count) {if(hadRecent)RefreshHooks();return;}
			reason="execution";
		}
		ev.should_break=true;
		pendingMemory=false;
		until.reset();
        RefreshHooks();
	}
    // An idle debugger must not acquire the event-bus mutex and walk a
    // callback list for every guest instruction and memory access. All
    // conditions are changed under the machine lock; activate only the
    // subscriptions that can actually observe or modify execution.
    void RefreshHooks() {
        const bool frozen=std::any_of(watches.begin(),watches.end(),[](const auto& w){return w.second>=0;});
        const bool nx=IsNx(),eps=chip.epscpu!=nullptr;
        const bool readPoint=nx && std::any_of(memory.begin(),memory.end(),[](const auto& b){return b.second.enabled&&!b.second.write;});
        const bool writePoint=nx && std::any_of(memory.begin(),memory.end(),[](const auto& b){return b.second.enabled&&b.second.write;});
        const bool execPoint=nx && !ignoreExecution && std::any_of(execution.begin(),execution.end(),[](const auto& b){return b.second.enabled;});
        const bool instruction=nx ? (compare!=0 || until.has_value() || execPoint || readPoint || writePoint || pendingMemory || recent)
                                  : (eps && compare!=0);
        const bool read=(nx||eps)&&(readPoint||frozen),write=(nx||eps)&&(writePoint||frozen);
        const std::array<bool,3> needed{instruction,read,write};
        for(size_t slot=0;slot<needed.size();++slot) {
            if(hooked[slot]==needed[slot])continue;
            connections[slot].SetEnabled(needed[slot]);
            hooked[slot]=needed[slot];
        }
    }
	void ResetTransient() {
		until.reset();
		pendingMemory=false;
		ignoreExecution=false;
		recent=0;
		reason="reset";
        RefreshHooks();
	}
	std::optional<uint32_t> NxCallReturn() const {
		// PC is a byte address on nX but advance wraps within its code segment.
		const auto pc=Pc();
		auto pc_after=pc;
		auto add_word=[&] { pc_after=(pc_after & 0xffff0000u)|((pc_after+2)&0xffffu); };
		for (unsigned i=0;i<4;++i) {
			const auto op=chip.mmu.ReadCode(pc_after);
			add_word();
			if ((op&0xf0ff)==0xf001) {add_word(); return pc_after;}
			if ((op&0xff1f)==0xf003) return pc_after;
			if ((op&0xff00)!=0xe300 && (op&0xff0f)!=0x900f && op!=0xfe9f) break;
		}
		return {};
	}
public:
	explicit DebugExecution(Emulator& emu) : emu(emu),chip(emu.chipset),calls(emu.debugEvents) {
		auto& e=emu.debugEvents;
        // Reserve the same ordered debugger slots before plugins subscribe.
        // Sleeping hooks do not enter the dispatch path when unused.
        if(IsNx()) {
            connections[0]=e.instruction.Subscribe([this](CPU&,InstructionEventArgs& ev){Instruction(ev);},false);
            connections[1]=e.read.Subscribe([this](MMU&,MemoryEventArgs& ev){MemoryAccess(ev,false);},false);
            connections[2]=e.write.Subscribe([this](MMU&,MemoryEventArgs& ev){MemoryAccess(ev,true);},false);
        } else if(chip.epscpu) {
            connections[0]=e.eps_instruction.Subscribe([this](InstructionEventArgs& ev){
                if(Matches(ev.stack_pointer)){reason="register";ev.should_break=true;}
            },false);
            auto apply=[this](MemoryEventArgs& ev){ApplyWatch(ev);};
            connections[1]=e.eps_read.Subscribe(apply,false);
            connections[2]=e.eps_write.Subscribe(apply,false);
        }
		connections[3]=e.reset.Subscribe([this](Chipset&){ResetTransient();});
		connections[4]=e.state_restored.Subscribe([this]{ResetTransient();});
		connections[5]=e.rom_changed.Subscribe([this]{until.reset();RefreshHooks();});
        RefreshHooks();
	}

	CallRecorder& Recorder() { return calls; } // caller holds the machine lock
	struct TraceOptions { bool enabled; unsigned capacity; };
	TraceOptions TraceSettings() const {
		const std::lock_guard lock(emu.access_mx);
		return {traceEnabled,traceCapacity};
	}
	bool ConfigureTrace(bool enabled,unsigned capacity,bool clear=false) {
		const std::lock_guard lock(emu.access_mx);
		if (!chip.epscpu || capacity>debug_constraints::traceMaxCapacity) return false;
		if (capacity!=traceCapacity) chip.epscpu->SetTraceCapacity(capacity);
		traceCapacity=capacity;
		if (enabled!=traceEnabled) chip.epscpu->EnableTrace(enabled);
		traceEnabled=enabled;
		if (clear) chip.epscpu->ClearTrace();
		return true;
	}
	bool IsNx() const { return !chip.t4x && !chip.epscpu; }
	uint32_t Pc() const {
		const std::lock_guard lock(emu.access_mx);
		if (chip.t4x) return chip.t4x->ProgramCounter();
		if (chip.epscpu) return chip.epscpu->ProgramCounter();
		return (uint32_t(chip.cpu.reg_csr.raw)<<16)|chip.cpu.reg_pc.raw;
	}
	uint32_t Link() const {
		const std::lock_guard lock(emu.access_mx);
		return (uint32_t(chip.cpu.reg_lcsr.raw)<<16)|chip.cpu.reg_lr.raw;
	}
	std::string_view Reason() const { const std::lock_guard lock(emu.access_mx); return reason; }
	void OnStop() {
		const std::lock_guard lock(emu.access_mx);
		if (IsNx()) return;
		auto stop=Other([](auto& c){return c.LastDebugStop();});
		if (stop.reason==DebugStopReason::ExecutionBreakpoint) reason="execution";
		else if (stop.reason==DebugStopReason::MemoryBreakpoint) reason="memory";
		else if (reason.empty()) reason="step";
	}
	void Pause() {
		const std::lock_guard lock(emu.access_mx);
		until.reset();
        RefreshHooks();
		if (!IsNx()) Other([](auto& c){ c.CancelDebugRun(); });
		emu.SetPaused(true);
		reason="pause";
	}
	bool Run(DebugRun action,uint32_t address=0) {
		const std::lock_guard lock(emu.access_mx);
		if (!emu.GetPaused() && action!=DebugRun::Continue) return false;
		if (action!=DebugRun::FreeRun) {ignoreExecution=false;RefreshHooks();}
		reason={};
		if (action==DebugRun::StepInto) {
			until.reset();
            RefreshHooks();
			const bool stepped=CpuDebugger(emu).step();
			if (stepped && reason.empty()) reason="step";
			return stepped;
		}
		if (!IsNx()) {
			if (!Other([&](auto& c) {
				switch(action) {
				case DebugRun::StepOver: c.RequestStepOver(); break;
				case DebugRun::StepOut: return c.RequestStepOut();
				case DebugRun::RunTo:
					if (address >= (chip.t4x ? chip.rom_data.size()/2 : chip.epscpu->RomWordCount())) return false;
					c.RequestRunToAddress(address); break;
				case DebugRun::FreeRun: c.RequestContinue(false); break;
				case DebugRun::Continue: c.RequestContinue(); break;
				default: return false;
				}
				return true;
			})) return false;
		} else if (action==DebugRun::StepOver) {
			until=NxCallReturn();
			if (!until) return Run(DebugRun::StepInto);
		} else if (action==DebugRun::StepOut) {
			auto destination=DebugReturnAddress(chip.cpu);
			if (!destination || *destination==0xffffff) return false;
			until=destination;
		} else if (action==DebugRun::RunTo) {
			if (!ValidExecutionAddress(address)) return false;
			until=address;
		} else {
			until.reset();
			ignoreExecution=action==DebugRun::FreeRun;
		}
        RefreshHooks();
		emu.SetPaused(false);
		return true;
	}

	bool ValidExecutionAddress(uint32_t address) const {
		if (chip.t4x) return address < 65536;
		if (chip.epscpu) return address < chip.epscpu->RomWordCount();
		return !(address&1) && address < NxCanonicalCodeBytes(chip.flash_data.size());
	}
	bool Configure(ExecutionBreakpoint bp) {
		const std::lock_guard lock(emu.access_mx);
		if (!ValidExecutionAddress(bp.address)) return false;
		if (IsNx()) {
			bp.hit_count=execution[bp.address].hit_count;
			execution[bp.address]=bp;
            RefreshHooks();
			return true;
		}
		return Other([&](auto& c) {
			for (auto old:c.ExecutionBreakpointDetails()) if (old.address==bp.address) bp.hit_count=old.hit_count;
			return c.ConfigureExecutionBreakpoint(bp);
		});
	}
	void RemoveExecution(uint32_t address) {
		const std::lock_guard lock(emu.access_mx);
		if (IsNx()) {execution.erase(address);RefreshHooks();}
		else Other([&](auto& c){c.RemoveExecutionBreakpoint(address);});
	}
	void ClearExecution() {
		const std::lock_guard lock(emu.access_mx);
		if (IsNx()) {execution.clear();RefreshHooks();}
		else Other([](auto& c){c.ClearExecutionBreakpoints();});
	}
	std::vector<ExecutionBreakpoint> ExecutionPoints() const {
		const std::lock_guard lock(emu.access_mx);
		if (!IsNx()) return Other([](auto& c){return c.ExecutionBreakpointDetails();});
		std::vector<ExecutionBreakpoint> result;
		for (const auto& [_,bp]:execution) result.push_back(bp);
		return result;
	}
	uint64_t MemoryVersion() const {
		const std::lock_guard lock(emu.access_mx);
		if (IsNx()) return memoryVersion;
		return Other([](auto& c){return c.MemoryBreakpointsVersion();});
	}
	bool Configure(MemoryBreakpoint bp) {
		const std::lock_guard lock(emu.access_mx);
		if (!IsNx()) return Other([&](auto& c){return c.AddMemoryBreakpoint(bp);});
		if (bp.address>0xfffff || bp.compare_data) return false;
		auto& item=memory[{bp.address,bp.write}];
		bp.hit_count=item.hit_count;
		item=bp;
        RefreshHooks();
		++memoryVersion;
		return true;
	}
	bool RemoveMemory(uint32_t address,bool write) {
		const std::lock_guard lock(emu.access_mx);
		if (!IsNx()) return Other([&](auto& c){return c.RemoveMemoryBreakpoint(address,write);});
		if (!memory.erase({address,write})) return false;
		ClearHits(address,write);
        RefreshHooks();
		++memoryVersion;
		return true;
	}
	std::vector<MemoryBreakpoint> MemoryPoints() const {
		const std::lock_guard lock(emu.access_mx);
		if (!IsNx()) return Other([](auto& c){return c.MemoryBreakpoints();});
		std::vector<MemoryBreakpoint> result;
		for (const auto& [_,bp]:memory) result.push_back(bp);
		return result;
	}
	std::vector<NxMemoryHit> NxHits(uint32_t address,bool write,size_t limit=512) const {
		const std::lock_guard lock(emu.access_mx);
		std::vector<NxMemoryHit> result;
		for (auto it=history.rbegin();it!=history.rend() && result.size()<limit;++it)
			if (it->address==address && it->write==write) result.push_back(*it);
		return result;
	}
	std::vector<MemoryBreakpointHit> CoreHits(uint32_t address,bool write) const {
		const std::lock_guard lock(emu.access_mx);
		if (IsNx()) return {};
		return Other([&](auto& c){return c.MemoryBreakpointHits(address,write);});
	}
	void ClearHits(std::optional<uint32_t> address={},bool write=false) {
		const std::lock_guard lock(emu.access_mx);
		if (!IsNx()) { Other([](auto& c){c.ClearMemoryBreakpointHits();}); return; }
		if (!address) history.clear();
		else std::erase_if(history,[&](const auto& hit){return hit.address==*address && hit.write==write;});
		recent=0;
        RefreshHooks();
	}
	bool CompareStack(uint8_t mode,uint32_t value) {
		const std::lock_guard lock(emu.access_mx);
		if (chip.t4x || mode>6 || value>(IsNx()?65535u:31u)) return false;
		compare=mode;
		target=value;
        RefreshHooks();
		return true;
	}
	std::pair<uint8_t,uint32_t> StackCompare() const {
		const std::lock_guard lock(emu.access_mx);
		return {compare,target};
	}
	bool Watch(uint32_t address, DebugWatchAction action, uint8_t value=0) {
		const std::lock_guard lock(emu.access_mx);
		if (chip.t4x || address >= (IsNx()?0x100000u:chip.epscpu->DebugLinearMemorySize())) return false;
		switch(action) {
		case DebugWatchAction::Add: watches.try_emplace(address,-1); RefreshHooks(); return true;
		case DebugWatchAction::Track: watches[address]=-1; RefreshHooks(); return true;
		case DebugWatchAction::Delete: {const bool removed=watches.erase(address)!=0;RefreshHooks();return removed;}
		case DebugWatchAction::Freeze: watches[address]=value; RefreshHooks(); return true;
		case DebugWatchAction::Write:
			auto it=watches.find(address);
			if(it==watches.end()) return false;
			if(it->second<0) return EditDebugByte(chip,address,value);
			it->second=value;
			return true;
		}
		return false;
	}
	std::vector<DebugAddressWatch> Watches() const {
		const std::lock_guard lock(emu.access_mx);
		std::vector<DebugAddressWatch> result;
		for (auto [a,v]:watches) result.push_back({a,v<0?PeekDebugByte(chip,a):uint8_t(v),v>=0});
		return result;
	}
	void ClearWatches() {
		const std::lock_guard lock(emu.access_mx);
		watches.clear();
        RefreshHooks();
	}
};

inline DebugExecution& DebuggerFor(Emulator& emu) {
	const std::lock_guard lock(emu.access_mx);
	if(!emu.debugExecution) emu.debugExecution=std::make_shared<DebugExecution>(emu);
	return *emu.debugExecution;
}

} // namespace casioemu
