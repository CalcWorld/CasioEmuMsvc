#include "Desktop/Frontend.hpp"
#define _NO_FUND_API
#include "Peripheral/OrdinaryLcdHistory.hpp"
#include "FileDialog.hpp"
#include "PluginApi.h"
#include "API/DebugStack.hpp"
#include "API/ExecutionTools.hpp"
#include "API/DebugHardware.hpp"
#include "API/DebugVariables.hpp"
#include "API/DebugSnapshots.hpp"
#include "PluginMan.h"
#include "SysDialog.h"
#include <AddressWindow.h>
#include <CallAnalysis.h>
#include <CPU.hpp>
#include <Chipset.hpp>
#include "Chipset/T4xCore.hpp"
#include <CodeViewer.hpp>
#include <CwiiHelp.h>
#include <Emulator.hpp>
#include <ePSCpu.h>
#include <HwController.h>
#include <Keyboard.hpp>
#include <MemBreakPoint.hpp>
#include <MMU.hpp>
#include <Models.h>
#include <SnapshotWindow.h>
#include <Ui.hpp>
#include <SDL.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>

extern std::vector<UIWindow*> windows;
extern SDL_Window* window;
extern Breakpoints* membp;

namespace {
	constexpr std::array<const char*, 0x40> kEps6800RegisterNames = {
		"indf0", "fsr0", "bsr", "indf1", "fsr1", "bsr1", "stkptr", "pcl",
		"pcm", "pch", "acc", "tabptrl", "tabptrm", "tabptrh", "lcddata", "status",
		"indf2", "fsr2", "bsr2", "r13", "r14", "r15", "r16", "r17",
		"r18", "r19", "r1a", "r1b", "r1c", "r1d", "r1e", "r1f",
		"cpucon", "post_id", "lcdarl", "lcdarh", "intsta", "tr0con", "trl0l", "trl0h",
		"t0cl", "t0ch", "tr1con", "trl1", "tr2wcon", "trl2", "lcdcon", "r2f",
		"stbcon", "porta", "pacon", "dcra", "pawake", "painten", "paintsta", "portb",
		"pbcon", "dcrb", "portc", "pccon", "dcrc", "portd", "porte", "dcrde"
	};

	constexpr std::array<const char*, 0x40> kEps6009RegisterNames = {
		"indf0", "fsr0", "bsr", "indf1", "fsr1", "bsr1", "stkptr", "pcl",
		"pcm", "lcdarl", "acc", "tabptrl", "tabptrm", "tabptrh", "lcddata", "status",
		"porta", "portb", "r12", "r13", "r14", "r15", "r16", "r17",
		"r18", "r19", "r1a", "r1b", "r1c", "r1d", "r1e", "r1f",
		"stbcon", "trintcon", "trintsta", "tr01con", "trl0l", "trl0h", "trl1", "tr2wcon",
		"trl2", "pacon", "pawake", "painten", "paintsta", "pbcon", "dcrb", "lcdcon",
		"post_id", "cpucon", "r32", "r33", "r34", "r35", "r36", "r37",
		"r38", "r39", "r3a", "r3b", "r3c", "r3d", "r3e", "r3f"
	};

	const std::array<const char*, 0x40>& EpsRegisterNames(bool eps6009) {
		return eps6009 ? kEps6009RegisterNames : kEps6800RegisterNames;
	}

	std::string EpsRegisterName(uint8_t address, bool eps6009) {
		const auto& names = EpsRegisterNames(eps6009);
		if (address < names.size())
			return names[address];
		char name[4]{};
		std::snprintf(name, sizeof(name), "r%02x", address);
		return name;
	}

	bool EpsRegisterAddress(const std::string& name, bool eps6009, uint8_t& address) {
		const auto& names = EpsRegisterNames(eps6009);
		for (size_t i = 0; i < names.size(); ++i) {
			if (name == names[i]) {
				address = static_cast<uint8_t>(i);
				return true;
			}
		}
		if (name.size() == 3 && name[0] == 'r' && std::isxdigit(static_cast<unsigned char>(name[1])) &&
			std::isxdigit(static_cast<unsigned char>(name[2]))) {
			char* end = nullptr;
			const auto parsed = std::strtoul(name.c_str() + 1, &end, 16);
			if (end && *end == '\0' && parsed < 0x80) {
				address = static_cast<uint8_t>(parsed);
				return true;
			}
		}
		if (name == "psw") address = 0x0f;
		else if (name == "sp") address = 0x06;
		else if (name == "dsr") address = 0x02;
		else if (eps6009 && name == "lcdarh") address = 0x09;
		else if (eps6009 && name == "tr0con") address = 0x23;
		else if (eps6009 && name == "tr1con") address = 0x23;
		else return false;
		return true;
	}
}

class PluginApi_Impl : public PluginApi {

	class IPlatformHost_Impl : public IPlatformHost {
	public:
		const char* GetInternalStoragePath() override {
#ifdef __ANDROID__
			return SDL_AndroidGetInternalStoragePath();
#else
			return ".";
#endif
		}
		const char* GetExternalStoragePath() override {
#ifdef __ANDROID__
			return SDL_AndroidGetExternalStoragePath();
#else
			return ".";
#endif
		}
		bool ShowFileOpenDialog(const char* title, const char* filters, char* selectedFilePath, size_t pathBufferSize) override {
			return FileDialog::ShowFileOpenDialog(title, filters, selectedFilePath, pathBufferSize);
		}
		void OpenSystemFileDialog(std::function<void(std::string)> callback) override {
			SystemDialogs::OpenFileDialog([callback](std::filesystem::path p) {
				callback(p.string());
			});
		}
		void SaveSystemFileDialog(const char* preferred_name, std::function<void(std::string)> callback) override {
			SystemDialogs::SaveFileDialog(preferred_name, [callback](std::filesystem::path p) {
				callback(p.string());
			});
		}
		void ShowMessageBox(const char* title, const char* message, int type) override {
			Uint32 flags = SDL_MESSAGEBOX_INFORMATION;
			if (type == 1)
				flags = SDL_MESSAGEBOX_WARNING;
			if (type == 2)
				flags = SDL_MESSAGEBOX_ERROR;
			SDL_ShowSimpleMessageBox(flags, title, message, window);
		}
	} platform_impl;

	class IMMU_Impl : public IMMU {
		uint8_t ReadData(size_t addr) override {
			if (auto* core = m_emu->chipset.t4x)
				return core->ReadDebugMemory(static_cast<unsigned>(addr));
			if (auto* eps = m_emu->chipset.epscpu)
				return eps->ReadDebugMemory(static_cast<uint32_t>(addr));
			return me_mmu->ReadData(addr);
		}
		void WriteData(size_t addr, uint8_t dat) override {
			if (auto* core = m_emu->chipset.t4x) {
				if (m_emu->GetPaused()) core->WriteDebugMemory(static_cast<unsigned>(addr), dat);
				return;
			}
			if (auto* eps = m_emu->chipset.epscpu) {
				eps->WriteDebugMemory(static_cast<uint32_t>(addr), dat);
				return;
			}
			me_mmu->WriteData(addr, dat);
		}
		uint16_t ReadCode(size_t addr) override {
			if (auto* core = m_emu->chipset.t4x)
				return addr < 0x20000 ? core->CodeWord(static_cast<uint16_t>(addr >> 1)) : 0;
			if (auto* eps = m_emu->chipset.epscpu) {
				/* IMMU addresses are bytes on the legacy path; the EPS core is
				 * word-addressed. */
				return eps->ReadCodeWord(static_cast<uint32_t>(addr >> 1));
			}
			return me_mmu->ReadCode(addr);
		}
		void WriteCode(size_t addr, uint8_t dat) override {
			const std::lock_guard lock(m_emu->access_mx);
			auto& chip=m_emu->chipset;
			if (chip.t4x) { chip.WriteTiCode(addr,{&dat,1}); return; }
			bool changed=false;
			if (chip.epscpu) {
				changed=casioemu::EditEpsCodeByte(chip,addr,dat,false,casioemu::DebugCodeByteOrder::LowByteFirst);
			} else if (addr<chip.rom_data.size()) {
				chip.rom_data[addr]=dat;
				changed=true;
			}
			if (changed) m_emu->debugEvents.rom_changed.Emit();
		}
	} mmu_impl;
	class ICPU_Impl : public ICPU {
		// 通过 ICPU 继承
		uint16_t* Register(const char* name) override {
			if (!name)
				return nullptr;
			auto it = m_emu->chipset.cpu.register_proxies.find(name);
			if (it == m_emu->chipset.cpu.register_proxies.end() || !it->second)
				return nullptr;
			return &it->second->raw;
		}
	} cpu_impl;
	class IEmulator_Impl : public IEmulator {
		// 通过 IEmulator 继承
		float* SolarPanelVoltage() override {
			return &m_emu->SolarPanelVoltage;
		}
		float* BatteryVoltage() override {
			return &m_emu->BatteryVoltage;
		}
		casioemu::ModelInfo* ModelDefinition() override {
			return &m_emu->ModelDefinition;
		}
		void RequestScreenshot() override {
			if (m_emu) if (auto* ui = casioemu::DesktopFrontend::For(*m_emu)) ui->screenshot_requested.store(true);
		}
		bool IsPaused() override {
			return m_emu->GetPaused();
		}
		void Pause() override {
			if (auto* eps = m_emu->chipset.epscpu)
				eps->CancelDebugRun();
			if (auto* core = m_emu->chipset.t4x) core->CancelDebugRun();
			m_emu->SetPaused(true);
		}
		void Resume() override {
			if (code_viewer)
				code_viewer->RequestContinue();
			else {
				if (auto* eps = m_emu->chipset.epscpu)
					eps->RequestContinue();
				m_emu->SetPaused(false);
			}
		}
		unsigned int GetCyclesPerSecond() override {
			return m_emu->cycles.cycles_per_second;
		}
		void SetCyclePerSecond(uint32_t cps) override {
			m_emu->cycles.cycles_per_second = cps;
		}
		void* GetRenderer() override {
			if (m_emu) if (auto* ui = casioemu::DesktopFrontend::For(*m_emu)) return ui->renderer;
			return nullptr;
		}
		void* GetInterfaceTexture() override {
			if (m_emu) if (auto* ui = casioemu::DesktopFrontend::For(*m_emu)) return ui->interface_texture;
			return nullptr;
		}
		std::string GetModelFilePath(std::string relative_path) override {
			return m_emu->GetModelFilePath(relative_path);
		}
		const char* GetRunningModelName() override {
			return m_emu->ModelDefinition.model_name.c_str();
		}
		const char* GetRunningRomPath() override {
			return m_emu->ModelDefinition.rom_path.c_str();
		}
	} emu_impl;
	class IChipset_Impl : public IChipset {
		// 通过 IChipset 继承
		void RaiseInterrupt(int index) override {
			if (m_emu->chipset.t4x) return;
			m_emu->chipset.RaiseMaskable(index);
		}
		void Tick() override {
			const std::lock_guard execution_lock(m_emu->access_mx);
			m_emu->chipset.Tick();
		}
		void SetStatus(RunStatus status) override {
			m_emu->chipset.run_mode = (casioemu::Chipset::RunMode)status;
		}
		RunStatus GetStatus() override {
			return RunStatus(m_emu->chipset.run_mode);
		}
		void* GetRom() override {
			return m_emu->chipset.rom_data.data();
		}
		size_t GetRomSize() override {
			return m_emu->chipset.rom_data.size();
		}
	} chipset_impl;
	class IKeyboard_Impl : public IKeyboard {
		// Delegates to the keyboard peripheral's IKeyboardAutomation
		casioemu::IKeyboardAutomation* GetKbd() {
			return (casioemu::IKeyboardAutomation*)m_emu->chipset.QueryInterface(
				typeid(casioemu::IKeyboardAutomation).name());
		}
		void Key(int ki, int ko, bool pressed) override {
			if (auto* kbd = GetKbd())
				kbd->Key(ki, ko, pressed);
		}
		void ReleaseAll() override {
			if (auto* kbd = GetKbd())
				kbd->ReleaseAll();
		}
		void PressCode(uint8_t code, bool pressed) override {
			if (auto* kbd = GetKbd())
				kbd->PressCode(code, pressed);
		}
	} keyboard_impl;
	class IDebugger_Impl : public IDebugger {
		static std::string NormalizeRegisterName(const char* name) {
			std::string normalized = name ? name : "";
			std::transform(normalized.begin(), normalized.end(), normalized.begin(),
				[](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			return normalized;
		}

		static uint32_t CurrentPc() {
			if (m_emu->chipset.t4x) return m_emu->chipset.t4x->ProgramCounter();
			if (m_emu->chipset.epscpu)
				return m_emu->chipset.epscpu->ProgramCounter();
			return (uint32_t)(m_emu->chipset.cpu.reg_csr << 16) | m_emu->chipset.cpu.reg_pc;
		}

	public:
		uint32_t GetProgramCounter() override {
			auto lock = std::lock_guard(m_emu->access_mx);
			return CurrentPc();
		}

		std::vector<DebugRegisterInfo> GetRegisters() override {
			auto lock = std::lock_guard(m_emu->access_mx);
			std::vector<DebugRegisterInfo> result;
			if (auto* core = m_emu->chipset.t4x) {
				const auto state = core->Snapshot();
				result.push_back({"pc", state.pc, 16});
				for (unsigned i = 0; i < state.reg.size(); ++i)
					result.push_back({"r" + std::to_string(i), state.reg[i], 4});
				return result;
			}
			if (auto* eps = m_emu->chipset.epscpu) {
				const auto snapshot = eps->DebugSnapshot();
				const bool eps6009 = m_emu->hardware_id == casioemu::HW_EPS6009;
				result.reserve(0x81);
				result.push_back({"pc", snapshot.program_counter, 24});
				for (uint32_t address = 0; address < snapshot.registers.size(); ++address)
					result.push_back({EpsRegisterName(static_cast<uint8_t>(address), eps6009),
						snapshot.registers[address], 8});
				return result;
			}

			result.reserve(m_emu->chipset.cpu.register_proxies.size());
			for (const auto& [name, reg] : m_emu->chipset.cpu.register_proxies) {
				if (!reg)
					continue;
				uint32_t value = reg->raw;
				uint32_t width = static_cast<uint32_t>(reg->type_size * 8);
				if (name == "pc") {
					value = CurrentPc();
					width = 20;
				}
				else if (name == "lr") {
					value = (uint32_t)(m_emu->chipset.cpu.reg_lcsr << 16) | m_emu->chipset.cpu.reg_lr;
					width = 20;
				}
				result.push_back({name, value, width});
			}
			return result;
		}

		bool ReadRegister(const char* name, uint32_t& value, uint32_t& bitWidth) override {
			const auto normalized = NormalizeRegisterName(name);
			for (const auto& reg : GetRegisters()) {
				if (reg.Name == normalized) {
					value = reg.Value;
					bitWidth = reg.BitWidth;
					return true;
				}
			}
			if (auto* eps = m_emu->chipset.epscpu) {
				/* Accept the same writable aliases (psw/sp/dsr) for reads. */
				uint8_t address = 0;
				if (EpsRegisterAddress(normalized, m_emu->hardware_id == casioemu::HW_EPS6009, address)) {
					value = eps->ReadDebugMemory(address);
					bitWidth = 8;
					return true;
				}
			}
			return false;
		}

		bool WriteRegister(const char* name, uint32_t value) override {
			auto lock = std::lock_guard(m_emu->access_mx);
			const auto normalized = NormalizeRegisterName(name);
			if (auto* core = m_emu->chipset.t4x) {
				if (!m_emu->GetPaused()) return false;
				if (normalized == "pc") { core->SetPc(static_cast<uint16_t>(value)); return true; }
				for (unsigned i = 0; i < 64; ++i) if (normalized == "r" + std::to_string(i)) {
					core->WriteMemory(0, i, static_cast<uint8_t>(value)); return true;
				}
				return false;
			}
			if (auto* eps = m_emu->chipset.epscpu) {
				if (normalized == "pc") {
					eps->SetPC(value);
					return true;
				}
				uint8_t address = 0;
				if (!EpsRegisterAddress(normalized, m_emu->hardware_id == casioemu::HW_EPS6009, address))
					return false;
				return eps->WriteDebugMemory(address, static_cast<uint8_t>(value));
			}
			if (normalized == "pc") {
				m_emu->chipset.cpu.reg_pc = static_cast<uint16_t>(value);
				m_emu->chipset.cpu.reg_csr = static_cast<uint16_t>(value >> 16);
				return true;
			}
			if (normalized == "lr") {
				m_emu->chipset.cpu.reg_lr = static_cast<uint16_t>(value);
				m_emu->chipset.cpu.reg_lcsr = static_cast<uint16_t>(value >> 16);
				return true;
			}
			auto it = m_emu->chipset.cpu.register_proxies.find(normalized);
			if (it == m_emu->chipset.cpu.register_proxies.end() || !it->second)
				return false;
			it->second->raw = static_cast<uint16_t>(value);
			return true;
		}

		std::vector<uint8_t> ReadMemory(uint32_t address, size_t size) override {
			auto lock = std::lock_guard(m_emu->access_mx);
			std::vector<uint8_t> result;
			result.reserve(size);
			if (auto* core = m_emu->chipset.t4x) {
				for (size_t i = 0; i < size; ++i) result.push_back(core->ReadDebugMemory(address + static_cast<unsigned>(i)));
				return result;
			}
			if (auto* eps = m_emu->chipset.epscpu) {
				for (size_t i = 0; i < size; ++i)
					result.push_back(eps->ReadDebugMemory(address + static_cast<uint32_t>(i)));
			}
			else {
				for (size_t i = 0; i < size; ++i)
					result.push_back(casioemu::PeekDebugByte(m_emu->chipset,address + i));
			}
			return result;
		}

		void WriteMemory(uint32_t address, const std::vector<uint8_t>& data) override {
			auto lock = std::lock_guard(m_emu->access_mx);
			if (auto* core = m_emu->chipset.t4x) {
				if (m_emu->GetPaused()) for (size_t i = 0; i < data.size(); ++i)
					core->WriteDebugMemory(address + static_cast<unsigned>(i), data[i]);
				return;
			}
			if (auto* eps = m_emu->chipset.epscpu) {
				for (size_t i = 0; i < data.size(); ++i)
					eps->WriteDebugMemory(address + static_cast<uint32_t>(i), data[i]);
			}
			else {
				for (size_t i = 0; i < data.size(); ++i)
					m_emu->chipset.mmu.WriteData(address + i, data[i]);
			}
		}

		std::vector<uint16_t> ReadCode(uint32_t address, size_t count) override {
			auto lock = std::lock_guard(m_emu->access_mx);
			std::vector<uint16_t> result;
			result.reserve(count);
			if (auto* core = m_emu->chipset.t4x) {
				for (size_t i = 0; i < count; ++i) {
					const uint64_t byte_address = static_cast<uint64_t>(address) + i * 2;
					result.push_back(byte_address < 0x20000 ? core->CodeWord(static_cast<uint16_t>(byte_address >> 1)) : 0);
				}
				return result;
			}
			if (auto* eps = m_emu->chipset.epscpu) {
				const uint32_t first_word_address = (address & ~1u) >> 1;
				for (size_t i = 0; i < count; ++i) {
					const uint64_t word_address = static_cast<uint64_t>(first_word_address) + i;
					result.push_back(word_address <= std::numeric_limits<uint32_t>::max()
						? eps->ReadCodeWord(static_cast<uint32_t>(word_address))
						: 0);
				}
			}
			else {
				for (size_t i = 0; i < count; ++i)
					result.push_back(m_emu->chipset.mmu.ReadCode(address + i * 2));
			}
			return result;
		}

		void WriteCode(uint32_t address,const std::vector<uint8_t>& data) override {
			const std::lock_guard lock(m_emu->access_mx);
			auto& chip=m_emu->chipset;
			if (chip.t4x) { chip.WriteTiCode(address,data); return; }
			bool changed=false;
			for (size_t i=0;i<data.size();++i) {
				const uint64_t byte_address=uint64_t(address)+i;
				if (byte_address>std::numeric_limits<uint32_t>::max()) break;
				if (chip.epscpu) {
					if (!casioemu::EditEpsCodeByte(chip,static_cast<size_t>(byte_address),data[i],false,
							casioemu::DebugCodeByteOrder::LowByteFirst)) break;
				} else {
					if (byte_address>=chip.rom_data.size()) break;
					chip.rom_data[static_cast<size_t>(byte_address)]=data[i];
				}
				changed=true;
			}
			if (changed) m_emu->debugEvents.rom_changed.Emit();
		}

		std::vector<DebugDisassemblyLine> GetDisassembly(uint32_t address, size_t count) override {
			std::vector<DebugDisassemblyLine> result;
			if (!code_viewer)
				return result;
			for (const auto& line : code_viewer->GetDisassembly(address, count))
				result.push_back({line.offset, line.srcbuf, line.is_label, std::max(line.xref_operand,0)});
			return result;
		}

		void Pause() override { casioemu::DebuggerFor(*m_emu).Pause(); }
		void Resume() override { casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::Continue); }
		void Reset() override {
			const std::lock_guard lock(m_emu->access_mx);
			const bool wasPaused = m_emu->GetPaused();
			m_emu->SetPaused(true);
			m_emu->chipset.Reset();
			m_emu->SetPaused(wasPaused);
		}
		bool StepInto() override { return casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::StepInto); }
		bool StepOver() override { return casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::StepOver); }
		bool StepOut() override { return casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::StepOut); }

		std::vector<uint32_t> GetExecutionBreakpoints() override {
			std::vector<uint32_t> result;
			for (const auto& bp:casioemu::DebuggerFor(*m_emu).ExecutionPoints()) if(bp.enabled) result.push_back(bp.address);
			return result;
		}
		bool AddExecutionBreakpoint(uint32_t address) override {
			return casioemu::DebuggerFor(*m_emu).Configure(casioemu::ExecutionBreakpoint{address,true});
		}
		bool RemoveExecutionBreakpoint(uint32_t address) override {
			casioemu::DebuggerFor(*m_emu).RemoveExecution(address);
			return true;
		}
		void ClearExecutionBreakpoints() override { casioemu::DebuggerFor(*m_emu).ClearExecution(); }

		std::vector<DebugMemoryBreakpointInfo> GetMemoryBreakpoints() override {
			std::vector<DebugMemoryBreakpointInfo> result;
			for (const auto& bp:casioemu::DebuggerFor(*m_emu).MemoryPoints())
				result.push_back({bp.address,bp.write,bp.break_when_hit,static_cast<size_t>(bp.hit_count),
					bp.enabled,bp.compare_data,bp.data,bp.mask,bp.skip_count});
			return result;
		}
		std::vector<DebugMemoryBreakpointHitInfo> GetMemoryBreakpointHits(uint32_t address,bool write) override {
			std::vector<DebugMemoryBreakpointHitInfo> result;
			auto& tools=casioemu::DebuggerFor(*m_emu);
			if (!tools.IsNx()) {
				for (const auto& record:tools.CoreHits(address,write)) {
					DebugMemoryBreakpointHitInfo hit{record.program_counter,0,{}};
					hit.Value=record.value;
					result.push_back(std::move(hit));
				}
				return result;
			}
			std::map<uint32_t,DebugMemoryBreakpointHitInfo> by_pc;
			for (const auto& record:tools.NxHits(address,write)) {
				if (by_pc.contains(record.pc)) continue;
				DebugMemoryBreakpointHitInfo hit{record.pc,record.lr,record.stack};
				hit.Value=record.value;
				// Preserve the v2 plugin's named register projection while native
				// protocol replies keep the typed snapshot's uppercase names.
				auto value=[&](const std::string& name) {
					for (const auto& reg:record.registers) if (reg.name==name) return reg.value;
					return uint32_t{};
				};
				hit.Registers={{"pc",record.pc,16},{"lr",record.lr,16},{"sp",value("SP"),16},
					{"dsr",value("DSR"),16},{"psw",value("PSW"),16}};
				for (unsigned i=0;i<16;++i) hit.Registers.push_back({"r"+std::to_string(i),value("R"+std::to_string(i)),8});
				for (unsigned i=0;i<16;i+=2) hit.Registers.push_back({"er"+std::to_string(i),value("ER"+std::to_string(i)),16});
				for (unsigned i=0;i<16;i+=4) {
					uint32_t xr=0;
					for(unsigned j=0;j<4;++j) xr|=value("R"+std::to_string(i+j))<<(j*8);
					hit.Registers.push_back({"xr"+std::to_string(i),xr,16});
				}
				by_pc.emplace(record.pc,std::move(hit));
			}
			for (auto& [pc,hit]:by_pc) result.push_back(std::move(hit));
			return result;
		}
		bool AddMemoryBreakpoint(uint32_t address,bool write,bool breakWhenHit,
			bool enabled,bool compareData,uint8_t data,uint8_t mask,uint64_t skipCount) override {
			return casioemu::DebuggerFor(*m_emu).Configure(casioemu::MemoryBreakpoint{address,write,enabled,
				breakWhenHit,compareData,data,mask,skipCount});
		}
		bool RemoveMemoryBreakpoint(uint32_t address,bool write) override {
			return casioemu::DebuggerFor(*m_emu).RemoveMemory(address,write);
		}
		void ClearMemoryBreakpoints() override {
			auto& tools=casioemu::DebuggerFor(*m_emu);
			for (const auto& bp:tools.MemoryPoints()) tools.RemoveMemory(bp.address,bp.write);
		}

		std::string GetBacktrace() override {
			auto lock = std::lock_guard(m_emu->access_mx);
			if (m_emu->chipset.t4x) return m_emu->chipset.t4x->GetBacktrace();
			return m_emu->chipset.epscpu ? m_emu->chipset.epscpu->GetBacktrace() : m_emu->chipset.cpu.GetBacktrace();
		}
		std::vector<DebugStackFrameInfo> GetStackFrames() override {
			auto lock = std::lock_guard(m_emu->access_mx);
			return casioemu::DebugStack(m_emu->chipset, [](uint32_t a){return lookup_symbol(a,g_labels);});
		}
		std::vector<DebugLabelInfo> GetLabels(const char* query, size_t limit) override {
			std::string needle = query ? query : "";
			std::transform(needle.begin(), needle.end(), needle.begin(),
				[](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			std::vector<DebugLabelInfo> result;
			for (const auto& label : g_labels) {
				std::string name = label.name;
				std::string lowered = name;
				std::transform(lowered.begin(), lowered.end(), lowered.begin(),
					[](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
				if (!needle.empty() && lowered.find(needle) == std::string::npos)
					continue;
				result.push_back({label.address, std::move(name)});
				if (limit && result.size() >= limit)
					break;
			}
			return result;
		}
		std::vector<DebugVariableInfo> GetVariables() override {
			auto variables = casioemu::ReadDebugVariables(*m_emu);
			std::vector<DebugVariableInfo> result;
			for (auto& row : variables.rows) {
				// Legacy plugin did not expose the synthetic Theta row.
				if (std::string_view(row.name)=="Theta") continue;
				DebugVariableInfo info;
				info.Name = row.name;
				info.RealAddress = row.real.address;
				info.RealValue = std::move(row.real.value);
				info.RealHex = std::move(row.real.hex);
				info.HasImaginaryPart = variables.complex && row.imaginary.has_value();
				if (info.HasImaginaryPart) {
					info.ImaginaryAddress = row.imaginary->address;
					info.ImaginaryValue = std::move(row.imaginary->value);
					info.ImaginaryHex = std::move(row.imaginary->hex);
				}
				result.push_back(std::move(info));
			}
			return result;
		}

		std::vector<DebugSnapshotInfo> GetSnapshots() override {
			std::vector<DebugSnapshotInfo> result;
			for (const auto& n : casioemu::DebugSnapshotTree(*m_emu))
				result.push_back({n.Id,n.ParentId,n.Label,n.Timestamp,n.PreviewSize,n.UncompressedStateSize});
			return result;
		}

		uint32_t SaveSnapshot(uint32_t parentId, const char* label) override {
			return casioemu::SaveDebugSnapshot(*m_emu,parentId,label && *label ? label : "MCP Snapshot",false);
		}

		bool LoadSnapshot(uint32_t id, std::string& error) override {
			try { casioemu::RestoreDebugSnapshot(*m_emu,id); return true; }
			catch (const std::exception& e) { error=e.what(); return false; }
		}

		bool DeleteSnapshot(uint32_t id) override {
			return casioemu::DeleteDebugSnapshot(*m_emu,id);
		}

		bool ExportSnapshots(const char* path, uint32_t id, bool subtree, std::string& error) override {
			if (!path || !*path) { error="Export path is unavailable"; return false; }
			try { casioemu::ExportDebugSnapshots(*m_emu,path,id,subtree); return true; }
			catch (const std::exception& e) { error=e.what(); return false; }
		}

		bool ImportSnapshots(const char* path, std::string& error) override {
			if (!path || !*path) { error="Import path is unavailable"; return false; }
			try { casioemu::ImportDebugSnapshots(*m_emu,path); return true; }
			catch (const std::exception& e) { error=e.what(); return false; }
		}

		std::vector<DebugAddressLockInfo> GetAddressLocks() override {
			return DebugGetAddressLocks();
		}
		void SetAddressLock(uint32_t address, uint8_t value, bool locked) override {
			DebugSetAddressLock(address, value, locked);
		}
		bool RemoveAddressLock(uint32_t address) override {
			return DebugRemoveAddressLock(address);
		}
		void ClearAddressLocks() override {
			DebugClearAddressLocks();
		}

		void StartCallRecording(bool filterCaller, uint32_t caller, bool filterCallee, uint32_t callee) override {
			DebugStartCallRecording(filterCaller, caller, filterCallee, callee);
		}
		void StopCallRecording() override {
			DebugStopCallRecording();
		}
		void ClearCallRecording() override {
			DebugClearCallRecording();
		}
		std::vector<DebugFunctionCallInfo> GetFunctionCalls(uint32_t function) override {
			return DebugGetFunctionCalls(function);
		}

		void SetCyclesPerSecond(uint32_t cps) override {
			casioemu::SetDebugClockHz(*m_emu,cps);
		}
		void SetPdValue(uint8_t value) override {
			casioemu::SetDebugHardware(*m_emu,casioemu::HardwareDebugControl::Pd,value);
		}
		DebugDisplaySettings GetDisplaySettings() override {
			const auto v = casioemu::ReadDebugHardware(*m_emu).display;
			return {v.threshold,v.brightness,v.buffer,v.fading,v.blending,v.residual,v.residual_alpha,v.audio};
		}
		void SetDisplaySettings(const DebugDisplaySettings& v) override {
			casioemu::SetDebugDisplay(*m_emu,{v.FlashingThreshold,v.FlashingBrightness,v.BufferSelect,
				v.FadingEnabled,v.FadingCoefficient,v.ResidualEnabled,v.ResidualAlphaScale,v.AudioEnabled});
		}
		DebugQrCodeInfo GetQrCode() override {
			const auto state = casioemu::ReadDebugQr(*m_emu);
			DebugQrCodeInfo result{state.Active, state.Complete, state.Version, state.Revision, state.Data};
			result.RealCurrentPage = state.RealCurrentPage;
			result.RealTotalPages = state.RealTotalPages;
			result.RealCurrentPageData = state.RealCurrentPageData;
			result.RealPageLengths = state.RealPageLengths;
			result.History.reserve(state.History.size());
			for (const auto& entry : state.History) {
				result.History.push_back({entry.Id, entry.Version, entry.Data});
			}
			return result;
		}
		void RequestScreenshot() override {
			if (m_emu) if (auto* ui = casioemu::DesktopFrontend::For(*m_emu)) ui->screenshot_requested.store(true);
		}
		void RequestRecording(bool start) override {
			if (m_emu) if (auto* ui = casioemu::DesktopFrontend::For(*m_emu)) {
				if (start) ui->recording_requested.store(true);
				else ui->recording_stop_requested.store(true);
			}
		}
		bool HotReloadRom(std::string& error) override {
			return casioemu::DebugReloadRom(*m_emu,error);
		}
	} debugger_impl;
	class Hooks_Impl : public Hooks {
		// 通过 Hooks 继承

		// 注册指令执行 hook，传入的 handler 只需要处理 InstructionEventArgs
		void SetupOnInstructionHook(std::function<void(InstructionEventArgs&)> handler) override {
			m_emu->debugEvents.instruction.ConnectForEmulator([handler](casioemu::CPU& /*cpu*/, InstructionEventArgs& args) {
					handler(args);
				});
			m_emu->debugEvents.eps_instruction.ConnectForEmulator([handler](InstructionEventArgs& args) { handler(args); });
		}

		// 注册函数调用 hook，传入的 handler 只需要处理 FunctionEventArgs
		void SetupOnCallFunctionHook(std::function<void(const FunctionEventArgs&)> handler) override {
			m_emu->debugEvents.call.ConnectForEmulator([handler](casioemu::CPU& /*cpu*/, const FunctionEventArgs& args) {
					handler(args);
				});
			m_emu->debugEvents.eps_call.ConnectForEmulator([handler](const EpsFunctionEventArgs& args) { handler(args.function); });
			m_emu->debugEvents.t4x_call.ConnectForEmulator([handler](const StandaloneFunctionEventArgs& args) { handler(args.function); });
		}

		// 注册函数返回 hook，传入的 handler 只需要处理 FunctionEventArgs
		void SetupOnFunctionReturnHook(std::function<void(const FunctionEventArgs&)> handler) override {
			m_emu->debugEvents.returned.ConnectForEmulator([handler](casioemu::CPU& /*cpu*/, const FunctionEventArgs& args) {
					handler(args);
				});
			m_emu->debugEvents.eps_returned.ConnectForEmulator([handler](const EpsFunctionEventArgs& args) { handler(args.function); });
			m_emu->debugEvents.t4x_returned.ConnectForEmulator([handler](const StandaloneFunctionEventArgs& args) { handler(args.function); });
		}

		// 注册内存读取 hook，传入的 handler 只需要处理 MemoryEventArgs
		void SetupOnMemoryReadHook(std::function<void(MemoryEventArgs&)> handler) override {
			m_emu->debugEvents.read.ConnectForEmulator([handler](casioemu::MMU& /*mmu*/, MemoryEventArgs& args) {
					handler(args);
				});
			m_emu->debugEvents.eps_read.ConnectForEmulator([handler](MemoryEventArgs& args) { handler(args); });
		}

		// 注册内存写入 hook，传入的 handler 只需要处理 MemoryEventArgs
		void SetupOnMemoryWriteHook(std::function<void(MemoryEventArgs&)> handler) override {
			m_emu->debugEvents.write.ConnectForEmulator([handler](casioemu::MMU& /*mmu*/, MemoryEventArgs& args) {
					handler(args);
				});
			m_emu->debugEvents.eps_write.ConnectForEmulator([handler](MemoryEventArgs& args) { handler(args); });
		}

		// 注册中断断点 hook，传入的 handler 只需要处理 InterruptEventArgs
		void SetupOnBrkHook(std::function<void(InterruptEventArgs&)> handler) override {
			m_emu->debugEvents.breakpoint.ConnectForEmulator([handler](casioemu::Chipset& /*chipset*/, InterruptEventArgs& args) {
				handler(args);
			});
		}

		// 注册中断 hook，传入的 handler 只需要处理 InterruptEventArgs
		void SetupOnInterruptHook(std::function<void(InterruptEventArgs&)> handler) override {
			m_emu->debugEvents.interrupt.ConnectForEmulator([handler](casioemu::Chipset& /*chipset*/, InterruptEventArgs& args) {
					handler(args);
				});
			m_emu->debugEvents.eps_interrupt.ConnectForEmulator([handler](casioemu::Chipset&, InterruptEventArgs& args) { handler(args); });
		}

		// 注册复位 hook，传入的 handler 无参数，但内部 hook 接收 Chipset 引用
		void SetupOnResetHook(std::function<void()> handler) override {
			m_emu->debugEvents.reset.ConnectForEmulator([handler](casioemu::Chipset& /*chipset*/) {
					handler();
				});
		}
	} hooks_impl;
	int GetVersion() override {
		/* v2: IDebugger::AddMemoryBreakpoint gained the extended parameters and
		 * DebugMemoryBreakpointInfo grew; plugins built against v1 headers must
		 * be rebuilt. */
		return 2;
	}
	void AddWindow(UIWindow* wnd) override {
		windows.push_back(wnd);
	}
	bool RegisterPlugin(const char* id, const char* name, int version) override {
        return RegisterPlugin(id, name, std::to_string(version).c_str(), "", "Legacy Plugin");
    }
	void* QueryInterface(const char* name) override {
		if (strcmp(name, typeid(IPlatformHost).name()) == 0)
			return &platform_impl;
		if (strcmp(name, typeid(IEmulator).name()) == 0)
			return &emu_impl;
		if (strcmp(name, typeid(ICPU).name()) == 0)
			return &cpu_impl;
		if (strcmp(name, typeid(IChipset).name()) == 0)
			return &chipset_impl;
		if (strcmp(name, typeid(IMMU).name()) == 0)
			return &mmu_impl;
		if (strcmp(name, typeid(Hooks).name()) == 0)
			return &hooks_impl;
		if (strcmp(name, typeid(IKeyboard).name()) == 0)
			return &keyboard_impl;
		if (strcmp(name, typeid(IDebugger).name()) == 0)
			return &debugger_impl;
		return m_emu->chipset.QueryInterface(name);
	}
	void* GetImGuiContext() override {
		return ImGui::GetCurrentContext();
	}
	void AssertFundamentalSTL(size_t a, size_t b, size_t c, size_t d) override {
		if (a != sizeof(std::string) || b != sizeof(std::vector<int>) || c != sizeof(std::map<int, int>) || d != sizeof(std::mutex)) {
			PANIC("STL size mismatch.");
		}
	}
	bool RegisterPlugin(const char* id, const char* name, const char* version, const char* author, const char* desc) override {
    casioemu::logger::Info("Plugin","Legacy plugin %s (%s) loaded",name?name:"Unknown",id?id:"");
    g_loadedPlugins.push_back({
        id ? id : "",
        name ? name : "",
        version ? version : "",
        author ? author : "",
        desc ? desc : ""
    });
    return true;
  }
};
PluginApi* g_pluginapi = new PluginApi_Impl();
