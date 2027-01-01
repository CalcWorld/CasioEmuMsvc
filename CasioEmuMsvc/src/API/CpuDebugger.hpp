#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/CPU.hpp"
#include "Chipset/ePSCpu.h"
#include "Chipset/T4xCore.hpp"
#include <string>
#include <string_view>
#include <mutex>
#include <optional>
#include <vector>

namespace casioemu {
struct DebugRegister {
	std::string name;
	uint32_t value, mask;
};
struct CpuSnapshot {
	std::string architecture;
	std::vector<DebugRegister> registers;
	uint32_t value(std::string_view name) const {
		for(const auto& r:registers) if(r.name==name) return r.value;
		return 0;
	}
};

// Only a single worker sampling pass owns these optional raw snapshots.
// CPU and Watch can observe the same instant without repeating an expensive
// ePS register/stack walk or TI register snapshot. Never keep them across ticks.
class DebugSample {
	Chipset& chip;
	std::optional<Eps6800DebugSnapshot> eps_;
	std::optional<T4xCore::DebugState> ti_;
public:
	explicit DebugSample(Chipset& value):chip(value) {}
	const Eps6800DebugSnapshot& eps() {
		if(!eps_)eps_.emplace(chip.epscpu->DebugSnapshot());
		return *eps_;
	}
	const T4xCore::DebugState& ti() {
		if(!ti_)ti_.emplace(chip.t4x->DebugSnapshot());
		return *ti_;
	}
	void invalidate(){eps_.reset();ti_.reset();}
};

// Call on the emulation thread between batches. No references into the CPU
// escape a snapshot. A zero mask means a derived or transient register.
class CpuDebugger {
	Emulator& emu;

	template<class Visit>
	void visit(Visit add,DebugSample* sample=nullptr) const {
		auto& chip = emu.chipset;
		DebugSample local(chip);
		auto& current=sample?*sample:local;
		if (auto* ti = chip.t4x) {
			const auto& s = current.ti();
			add("PC",s.pc,0xffff,[&](auto v){ ti->SetPc(uint16_t(v)); });
			add("SP",((s.reg[9]&7)*16+(s.reg[8]&14))/2,0,[](auto){});
			for (unsigned i=0; i<s.reg.size(); ++i)
				add("R"+std::to_string(i),s.reg[i],15,[&](auto v){ ti->WriteDebugMemory(i,uint8_t(v)); });
			return;
		}
		if (auto* eps = chip.epscpu) {
			const auto& s = current.eps();
			add("PC",s.program_counter,0xffffff,[&](auto v){ eps->SetPC(v); });
			auto sfr = [&](const char* name, unsigned index) {
				add(name,s.registers[index],255,[&](auto v){ eps->WriteDebugMemory(index,uint8_t(v)); });
			};
			sfr("ACC",0x0a);
			sfr("STATUS",0x0f);
			sfr("STKPTR",0x06);
			sfr("FSR0",0x01); sfr("BSR0",0x02);
			sfr("FSR1",0x04); sfr("BSR1",0x05);
			sfr("FSR2",0x11); sfr("BSR2",0x12);
			unsigned n=0;
			for (int i : {1,4,17}) {
				bool ram = (s.registers[i]&128)!=0;
				add("INDF"+std::to_string(n++), (s.registers[i]&127) | (ram ? s.registers[i+1]<<7 : 0),
					ram ? 0x7fff : 127, [&](auto v){
						eps->WriteDebugMemory(i,(v&127)|(ram ? 128 : 0));
						if (ram) eps->WriteDebugMemory(i+1,uint8_t(v>>7));
					});
			}
			add("LCDAR",((s.registers[0x23]&3)<<8)|s.registers[0x22],1023,[&](auto v){
				eps->WriteDebugMemory(0x22,uint8_t(v));
				eps->WriteDebugMemory(0x23,(s.registers[0x23]&252)|(v>>8));
			});
			return;
		}
		auto& cpu = chip.cpu;
		auto reg = [&](std::string name, CPU::RegisterStub& r, unsigned mask) {
			add(name,r.raw,mask,[&](auto v){ r.raw = uint16_t(v); });
		};
		reg("PC",cpu.reg_pc,0xfffe);
		reg("CSR",cpu.reg_csr,cpu.impl_csr_mask);
		reg("SP",cpu.reg_sp,0xffff);
		reg("EA",cpu.reg_ea,0xffff);
		reg("LR",cpu.reg_lr,0xffff);
		reg("LCSR",cpu.reg_lcsr,cpu.impl_csr_mask);
		reg("PSW",cpu.reg_psw,255);
		reg("DSR",cpu.reg_dsr,0);
		for (unsigned i=0; i<16; ++i) reg("R"+std::to_string(i),cpu.reg_r[i],255);
		for (unsigned i=0; i<16; i+=2)
			add("ER"+std::to_string(i),cpu.reg_r[i].raw|(cpu.reg_r[i+1].raw<<8),0,[](auto){});
		for (unsigned i=0; i<16; ++i) reg("CR"+std::to_string(i),cpu.reg_cr[i],255);
		for (unsigned i=1; i<=3; ++i) {
			reg("ELR"+std::to_string(i),cpu.reg_elr[i],0xffff);
			reg("ECSR"+std::to_string(i),cpu.reg_ecsr[i],cpu.impl_csr_mask);
			reg("EPSW"+std::to_string(i),cpu.reg_epsw[i],255);
		}
	}
public:
	explicit CpuDebugger(Emulator& emulator) : emu(emulator) {}
	std::string_view Architecture() const {
		const auto& chip=emu.chipset;
		return chip.t4x?"T4x":chip.epscpu?"ePS":
			chip.cpu.cpu_model==CPU::CM_NX_U16?"nX-U16":"nX-U8";
	}
	CpuSnapshot snapshot(DebugSample* sample=nullptr) const {
		const std::lock_guard lock(emu.access_mx);
		return SnapshotWhileStopped(sample);
	}
	// On the CPU thread, memory-event callbacks already run under the batch lock.
	CpuSnapshot SnapshotWhileStopped(DebugSample* sample=nullptr) const {
		CpuSnapshot s;
		s.architecture=Architecture();
		visit([&](const std::string& name, uint32_t value, uint32_t mask, auto) {
			s.registers.push_back({name,value,mask});
		},sample);
		return s;
	}
	bool write(const std::string& target, uint32_t value) {
		const std::lock_guard lock(emu.access_mx);
		if (!emu.GetPaused()) return false;
		bool ok = false;
		visit([&](const std::string& name, uint32_t, uint32_t mask, auto set) {
			if (name == target && mask && !(value & ~mask)) {
				set(value);
				ok = true;
			}
		});
		return ok;
	}
	bool step() {
		const std::lock_guard lock(emu.access_mx);
		if (!emu.GetPaused()) return false;
		auto& chip = emu.chipset;
		if (auto* ti = chip.t4x) {
			const auto count = ti->Snapshot().instructions;
			ti->RequestStepInto();
			return chip.StepTiMultiView() && ti->Snapshot().instructions == count+1;
		}
		if (auto* eps = chip.epscpu) {
			const auto count = eps->DebugSnapshot().instruction_count;
			eps->RequestStepInto();
			chip.RunEpsFrame();
			eps->CancelDebugRun();
			return eps->DebugSnapshot().instruction_count == count+1;
		}
		// Include peripherals, clock dividers and pending interrupts. Bound the
		// wait for a sleeping device, and never infer retirement from PC changes.
		for (unsigned i=0; i<65536; ++i) {
			if (chip.TickNx()) return true;
			if (chip.WaitingForTiKey()) break;
		}
		return false;
	}
};
}
