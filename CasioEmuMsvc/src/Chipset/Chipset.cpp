#include "Models/ModelExtraKeys.hpp"
#include "ModelFirmware.hpp"
#include "Platform/Clock.hpp"
#include "Chipset.hpp"

#include "5800Flash.h"
#include "Audio.h"
#include "BCDCalc.hpp"
#include "BatteryBackedRAM.hpp"
#include "CPU.hpp"
#include "Emulator.hpp"
#include "ExternalInterrupts.hpp"
#include "Flash.hpp"
#include "Core/DebugEvents.hpp"
#include "IOPorts.hpp"
#include "InterruptSource.hpp"
#include "Keyboard.hpp"
#include "Logger.hpp"
#include "MMU.hpp"
#include "Miscellaneous.hpp"
#include "ModelInfo.h"
#include "ModelConfig.h"
#include "Models.h"
#include "Peripheral/SD/FakeSdCard.h"
#include "PowerSupply.hpp"
#include "ROMWindow.hpp"
#include "RealTimeClock.hpp"
#include "Romu.h"
#include "Screen.hpp"
#include "StandbyControl.hpp"
#include "Timer.hpp"
#include "TimerBaseCounter.hpp"
#include "Uart.h"
#include "WatchdogTimer.hpp"
#include "ePSCpu.h"
#include "T4xCore.hpp"
#include <ML620Ports.h>
#include <Spi.h>
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <type_traits>

namespace casioemu {
	constexpr uint32_t EPS_RAM_SAVE_INTERVAL_MS = 10 * 1000;

	void* Chipset::QueryInterface(const char* name) {
		auto d = (void*)0;
		for (auto& phe : peripherals) {
			if ((d = phe->QueryInterface(name)))
				return d;
		}
		return nullptr;
	}
	Chipset::Chipset(Emulator& _emulator) : emulator(_emulator), cpu(*new CPU(emulator)), mmu(*new MMU(emulator)) {
		tiDiagMode = false;
		tiKey = 0;
	}

	void Chipset::SetupEpsCpu() {
		const auto* descriptor = FindHardwareDescriptor(emulator.hardware_id);
		if (!descriptor || descriptor->eps_variant == EpsVariant::None)
			PANIC("Missing EPS hardware descriptor for id %u\n", emulator.hardware_id);
		epscpu = new ePSCPU(descriptor->eps_variant);
		auto parse_byte_extra = [&](const char* name, uint8_t fallback) {
			const auto item = emulator.ModelDefinition.extra.find(name);
			if (item == emulator.ModelDefinition.extra.end())
				return fallback;
			try {
				size_t consumed = 0;
				const auto value = std::stoul(item->second, &consumed, 0);
				if (consumed != item->second.size() || value > 0xff)
					throw std::invalid_argument("invalid byte");
				return static_cast<uint8_t>(value);
			}
			catch (const std::exception&) {
				PANIC("Invalid EPS6800 %s value: %s",name,item->second.c_str());
			}
			return fallback;
		};
		const uint8_t port_c_input_mask = parse_byte_extra(model_extra::PortCInputMask, 0);
		const uint8_t port_c_input_value = parse_byte_extra(model_extra::PortCInputValue, 0);
		const uint8_t port_b_input_mask = parse_byte_extra(model_extra::PortBInputMask, 0);
		const uint8_t port_b_input_value = parse_byte_extra(model_extra::PortBInputValue, 0);
		epscpu->SetPortBInput(port_b_input_mask, port_b_input_value);
		epscpu->SetPortCInput(port_c_input_mask, port_c_input_value);
		const auto ice_timer_entry = emulator.ModelDefinition.extra.find(model_extra::IceTimerScheduling);
		const bool ice_timer_scheduling = ice_timer_entry != emulator.ModelDefinition.extra.end() &&
			ice_timer_entry->second != "0" && ice_timer_entry->second != "false";
		epscpu->SetIceTimerScheduling(ice_timer_scheduling);
		const auto timer_divisor = emulator.ModelDefinition.extra.find(model_extra::TimerCycleDivisor);
		if (timer_divisor != emulator.ModelDefinition.extra.end()) {
			try {
				size_t consumed = 0;
				const auto value = std::stoul(timer_divisor->second, &consumed, 0);
				if (consumed != timer_divisor->second.size() || value == 0 ||
					value > std::numeric_limits<uint32_t>::max())
					throw std::invalid_argument("invalid timer divisor");
				epscpu->SetTimerCycleDivisor(static_cast<uint32_t>(value));
			}
			catch (const std::exception&) {
				PANIC("Invalid EPS6800 timer_cycle_divisor value: %s",timer_divisor->second.c_str());
			}
		}
		else if (ice_timer_scheduling && emulator.eps_timer1_source_hz != 0) {
			const auto divisor = std::max(1u,
				static_cast<uint32_t>((emulator.cycles_per_second + (emulator.eps_timer1_source_hz / 2)) /
					emulator.eps_timer1_source_hz));
			epscpu->SetTimerCycleDivisor(divisor);
		}
		epscpu->SetDebugHooks(
			[this](uint32_t pc_before, uint32_t pc_after, uint8_t stack_pointer) {
                if(!emulator.debugEvents.eps_instruction.HasSubscribers())return false;
				InstructionEventArgs args{pc_before, pc_after};
				args.stack_pointer = stack_pointer;
				emulator.debugEvents.eps_instruction.Emit(args);
				return args.should_break;
			},
			[this](uint32_t pc, uint32_t lr, bool call, uint32_t accumulator, const std::string& backtrace) {
				EpsFunctionEventArgs args{{pc, lr}, accumulator, backtrace};
				if (call) {
					emulator.debugEvents.eps_call.Emit(args);
				}
				else {
					emulator.debugEvents.eps_returned.Emit(args);
				}
			},
			[this](uint32_t address, uint8_t& value, bool write) {
                if(!(write?emulator.debugEvents.eps_write.HasSubscribers():emulator.debugEvents.eps_read.HasSubscribers()))return false;
				MemoryEventArgs args{address, false, value};
				if (write) {
					emulator.debugEvents.eps_write.Emit(args);
				}
				else {
					emulator.debugEvents.eps_read.Emit(args);
				}
				value = args.value;
				return args.handled;
			},
			[this](uint8_t index) {
                if(!emulator.debugEvents.eps_interrupt.HasSubscribers())return;
				InterruptEventArgs args{index};
				emulator.debugEvents.eps_interrupt.Emit(*this, args);
			},
            [this](bool call) {
                return call?emulator.debugEvents.eps_call.HasSubscribers():emulator.debugEvents.eps_returned.HasSubscribers();
            });
	}

	void Chipset::Setup() {
		for (size_t ix = 0; ix != INT_COUNT; ++ix)
			interrupts_active[ix] = false;
		pending_interrupt_count = 0;

		real_hardware = emulator.ModelDefinition.real_hardware;

		if (!IsEpsFamily(emulator.hardware_id) && emulator.hardware_id != HW_TI_MULTI_VIEW) {
			cpu.SetMemoryModel(emulator.hardware_id == HW_SOLARII ? CPU::MM_SMALL : CPU::MM_LARGE);
			cpu.SetCPUModel(emulator.hardware_id == HW_CLASSWIZ || emulator.hardware_id == HW_CLASSWIZ_II || emulator.hardware_id == HW_TI_MATH_PRINT ? CPU::CM_NX_U16 : CPU::CM_NX_U8);

            std::initializer_list<int> segments_solar{0}, segments_es_plus{0, 1, 2, 8}, segments_fx_5800p{
                0, 1, 4, 8, 9, 10, 11, 12, 13, 14, 15
            }, segments_classwiz{0, 1, 2, 3, 4, 5}, segments_classwiz_ii{
                0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
            };
            for (auto segment_index: emulator.hardware_id == HW_SOLARII
                                         ? segments_solar
                                         : emulator.hardware_id == HW_ES_PLUS
                                               ? segments_es_plus
                                               : emulator.hardware_id == HW_FX_5800P
                                                     ? segments_fx_5800p
                                                     : emulator.hardware_id == HW_CLASSWIZ
                                                           ? segments_classwiz
                                                           : segments_classwiz_ii)
				mmu.GenerateSegmentDispatch(segment_index);
		}
		else if (emulator.hardware_id == HW_TI_MULTI_VIEW) {
			const auto banks = emulator.ModelDefinition.extra.find(model_extra::TiDramBanks);
			unsigned dram_banks = 8;
			if (banks != emulator.ModelDefinition.extra.end()) {
				const auto& value = banks->second;
				const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), dram_banks);
				if (error != std::errc{} || end != value.data() + value.size() || dram_banks < 1 || dram_banks > 14)
					PANIC("Invalid ti_dram_banks '%s': expected an integer from 1 to 14",value.c_str());
			}
			t4x = new T4xCore(dram_banks);
		}
		else {
			SetupEpsCpu();
		}
		ConstructPeripherals();
	}

	Chipset::~Chipset() {
		{
			const std::lock_guard lock(eps_ram_save_thread_mutex);
			eps_ram_save_thread_stop = true;
		}
		eps_ram_save_thread_cv.notify_all();
		if (eps_ram_save_thread.joinable())
			eps_ram_save_thread.join();
		PersistEpsRam();
		DestructPeripherals();
		if (!IsEpsFamily(emulator.hardware_id) && emulator.hardware_id != HW_TI_MULTI_VIEW) {
			DestructClockGenerator();
			DestructInterruptSFR();
		}
		const std::lock_guard lock(eps_ram_save_mutex);
		delete t4x;
		delete epscpu;
		epscpu = nullptr;
		delete& mmu;
		delete& cpu;
	}

	void Chipset::PersistEpsRam() {
		if (emulator.storage == Emulator::Storage::Host) return;
		const std::lock_guard lock(eps_ram_save_mutex);
		if (!epscpu)
			return;
		try {
			emulator.WriteModelSessionResource("ram.dmp", epscpu->ExportRam());
			logger::Info("EPS","RAM image saved to ram.dmp");
		}
		catch (const std::exception& error) {
			logger::Warn("EPS","Failed to save RAM image: %s",ModelErrorForLog(error).c_str());
		}
	}

	bool Chipset::ReloadRom(std::string& error) {
		std::vector<unsigned char> data;
		try {
			data = emulator.ReadModelResource(emulator.ModelDefinition.rom_path);
		}
		catch (const std::exception&) {
			error = "Failed to open ROM file";
			return false;
		}

		if (t4x) {
			if (!t4x->LoadRom(data)) { error = "Invalid T4x ROM image"; return false; }
			rom_data = std::move(data);
		}
		else if (epscpu) {
			if (!epscpu->LoadRom(data, epscpu->RomFormat())) {
				error = "Invalid EPS6800 ROM image";
				return false;
			}
			rom_data = std::move(data);
		}
		else {
			std::copy_n(data.begin(), std::min(data.size(), rom_data.size()), rom_data.begin());
		}

		Reset();
		emulator.debugEvents.rom_changed.Emit();
		if (on_rom_changed) on_rom_changed();
		error.clear();
		return true;
	}

	bool Chipset::WriteTiCode(size_t address, std::span<const uint8_t> bytes) {
		return emulator.GetPaused() && CommitTiCode(address, bytes);
	}

	// Serialize editor writes with StepTiMultiView, including debug-stack side
	// effects and ROM notifications. Plugin writes still require a paused CPU.
	void Chipset::WriteTiEditorMemory(unsigned address, uint8_t value) {
		const std::lock_guard execution_lock(emulator.access_mx);
		if (t4x) t4x->WriteDebugMemory(address, value);
	}

	bool Chipset::WriteTiEditorCodeByte(size_t address, uint8_t value) {
		const std::lock_guard execution_lock(emulator.access_mx);
		return CommitTiCode(address, {&value, 1});
	}

	bool Chipset::CommitTiCode(size_t address, std::span<const uint8_t> bytes) {
		if (!t4x || address >= rom_data.size()) return false;
		const size_t count = std::min(bytes.size(), rom_data.size() - address);
		if (!count) return false;
		for (size_t i = 0; i < count; ++i) {
			t4x->WriteCodeByte(static_cast<unsigned>(address + i), bytes[i]);
			rom_data[address + i] = bytes[i];
		}
		emulator.debugEvents.rom_changed.Emit();
		if (on_rom_changed) on_rom_changed();
		return true;
	}

	void Chipset::ConstructInterruptSFR() {
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			WDT_enabled = true;
			EffectiveMICount = 59;
			MaskableInterrupts = new InterruptSource[59];
			// Source i represents IE/IRQ bit i+1. TI vectors use the bit
			// number, unlike the CASIO vector numbering (see AcceptInterrupt).
			for (size_t i = 0; i < EffectiveMICount; i++)
				MaskableInterrupts[i].Setup(i + INT_MASKABLE, emulator);
			region_int_mask.Setup(
				0xF010, 8, "Chipset/InterruptMask", this,
				[](MMURegion* region, size_t offset) {
					offset -= region->base;
					Chipset* chipset = (Chipset*)region->userdata;
					return (uint8_t)((chipset->data_int_mask >> (offset * 8)) & 0xFF);
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					offset -= region->base;
					Chipset* chipset = (Chipset*)region->userdata;
					const uint64_t mask = (uint64_t{1} << (chipset->EffectiveMICount + 1)) - (chipset->WDT_enabled ? 1 : 2);
					chipset->data_int_mask = (chipset->data_int_mask & (~(static_cast<unsigned long long>(0xFF) << (offset * 8)))) | (static_cast<unsigned long long>(data) << (offset * 8));
					chipset->data_int_mask &= mask;
					for (size_t i = 0; i < chipset->EffectiveMICount; i++) {
						chipset->MaskableInterrupts[i].SetEnabled(chipset->data_int_mask & (static_cast<unsigned long long>(1) << (i + 1)));
					}
					// WDTINT is non-maskable; IE0 does not gate it on TI.
				},
				emulator);
			region_int_pending.Setup(
				0xF010 + 0x8, 0x8, "Chipset/InterruptPending", this,
				[](MMURegion* region, size_t offset) {
					offset -= region->base;
					Chipset* chipset = (Chipset*)region->userdata;
					return (uint8_t)((chipset->data_int_pending >> (offset * 8)) & 0xFF);
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					offset -= region->base;
					Chipset* chipset = (Chipset*)region->userdata;
					uint64_t mask = (uint64_t{1} << (chipset->EffectiveMICount + 1)) - 1;
					chipset->data_int_pending = (chipset->data_int_pending & (~(uint64_t{0xFF} << (offset * 8)))) | (uint64_t{data} << (offset * 8));
					chipset->data_int_pending &= mask;
					for (size_t i = 0; i < chipset->EffectiveMICount; i++) {
						if (chipset->data_int_pending & (static_cast<unsigned long long>(1) << (i + 1)))
							chipset->MaskableInterrupts[i].TryRaise();
						else
							chipset->MaskableInterrupts[i].ResetInt();
					}
					if (chipset->data_int_pending & 1) {
						chipset->RaiseNonmaskable();
					}
					else {
						chipset->ResetNonmaskable();
					}
				},
				emulator);
			return;
		}
		EffectiveMICount = emulator.hardware_id == HW_ES_PLUS ? 12 : emulator.hardware_id == HW_CLASSWIZ ? 17
			: 21;
		MaskableInterrupts = new InterruptSource[EffectiveMICount];
		for (size_t i = 0; i < EffectiveMICount; i++) {
			MaskableInterrupts[i].Setup(i + INT_MASKABLE, emulator);
		}
		isMIBlocked = false;

		// WDTINT is unused
		auto mask_len = 4;
		region_int_mask.Setup(
			0xF010, mask_len, "Chipset/InterruptMask", this,
			[](MMURegion* region, size_t offset) {
				offset -= region->base;
				Chipset* chipset = (Chipset*)region->userdata;
				return (uint8_t)((chipset->data_int_mask >> (offset * 8)) & 0xFF);
			},
			[](MMURegion* region, size_t offset, uint8_t data) {
				offset -= region->base;
				Chipset* chipset = (Chipset*)region->userdata;
				size_t mask = (static_cast<size_t>(1) << (chipset->EffectiveMICount + 1)) - (chipset->WDT_enabled ? 1 : 2);
				chipset->data_int_mask = (chipset->data_int_mask & (~(static_cast<unsigned long long>(0xFF) << (offset * 8)))) | (static_cast<unsigned long long>(data) << (offset * 8));
				chipset->data_int_mask &= mask;
				for (size_t i = 0; i < chipset->EffectiveMICount; i++) {
					chipset->MaskableInterrupts[i].SetEnabled(chipset->data_int_mask & (static_cast<unsigned long long>(1) << (i + 1)));
				}
				if (chipset->data_int_mask & 1) {
					if (chipset->GetInterruptPendingSFR(4))
						chipset->RaiseNonmaskable();
				}
				else {
					chipset->ResetNonmaskable();
				}
			},
			emulator);

		region_int_pending.Setup(
			0xF010 + mask_len, mask_len, "Chipset/InterruptPending", this,
			[](MMURegion* region, size_t offset) {
				offset -= region->base;
				Chipset* chipset = (Chipset*)region->userdata;
				return (uint8_t)((chipset->data_int_pending >> (offset * 8)) & 0xFF);
			},
			[](MMURegion* region, size_t offset, uint8_t data) {
				offset -= region->base;
				Chipset* chipset = (Chipset*)region->userdata;
				size_t mask = (1 << (chipset->EffectiveMICount + 1)) - (chipset->WDT_enabled ? 1 : 2);
				chipset->data_int_pending = (chipset->data_int_pending & (~(0xFF << (offset * 8)))) | (data << (offset * 8));
				chipset->data_int_pending &= mask;
				for (size_t i = 0; i < chipset->EffectiveMICount; i++) {
					if (chipset->data_int_pending & (static_cast<unsigned long long>(1) << (i + 1)))
						chipset->MaskableInterrupts[i].TryRaise();
					else
						chipset->MaskableInterrupts[i].ResetInt();
				}
				if (chipset->data_int_pending & 1) {
					if (chipset->data_int_mask & 1)
						chipset->RaiseNonmaskable();
				}
				else {
					chipset->ResetNonmaskable();
				}
			},
			emulator);
	}

	void Chipset::ResetInterruptSFR() {
		data_int_mask = 0;
		data_int_pending = 0;
		for (size_t i = 0; i < EffectiveMICount; i++) {
			MaskableInterrupts[i].SetEnabled(false);
			MaskableInterrupts[i].ResetInt();
		}
		ResetNonmaskable();
	}

	void Chipset::DestructInterruptSFR() {
		region_int_pending.Kill();
		region_int_mask.Kill();
	}

	void Chipset::ConstructClockGenerator() {
		LSCLKFreq = emulator.hardware_id == HW_TI_MATH_PRINT ? 32768 : 16384;

		ResetClockGenerator();
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			region_FCON.Setup(
				0xF002, 1, "ClockGenerator/FCON0", this,
				[](MMURegion* region, size_t) {
					Chipset* chipset = (Chipset*)region->userdata;
					return chipset->data_FCON;
				},
				[](MMURegion* region, size_t, uint8_t data) {
					Chipset* chipset = (Chipset*)region->userdata;
					uint8_t OSCLK = data & 0x7;
					chipset->data_FCON = data & 0b11111;
					chipset->ClockDiv = 1 << std::min<int>(OSCLK, 5);
				},
				emulator);
			region_FCON1.Setup(
				0xF003, 1, "ClockGenerator/FCON1", this,
				[](MMURegion* region, size_t) {
					Chipset* chipset = (Chipset*)region->userdata;
					return chipset->data_FCON1;
				},
				[](MMURegion* region, size_t, uint8_t data) {
					Chipset* chipset = (Chipset*)region->userdata;
					chipset->data_FCON1 = data & 0b11010111;
					// Disabling RC oscillation automatically selects LSCLK.
					if (!(chipset->data_FCON1 & 0x02)) chipset->data_FCON1 &= ~uint8_t{0x01};
					chipset->LSCLKMode = !(chipset->data_FCON1 & 0x1);
				},
				emulator);
			region_LTBR.Setup(
				0xf060, 1, "TimerBaseCounter/LTBR", this,
				[](MMURegion* region, size_t) {
					Chipset* chipset = (Chipset*)region->userdata;
					return chipset->data_LTBR;
				},
				[](MMURegion* region, size_t, uint8_t data) {
					Chipset* chipset = (Chipset*)region->userdata;
					chipset->data_LTBR = 0;
					chipset->LTBCReset = true;
					chipset->LSCLKTick = true;
					chipset->LSCLKTickCounter = 0;
					chipset->LSCLKTimeCounter = 0;
					chipset->LSCLKFreqAddition = 0;
				},
				emulator);
			region_LTBADJ.Setup(
				0xF062, 2, "TimerBaseCounter/LTBADJ", this,
				[](MMURegion* region, size_t offset) {
					Chipset* chipset = (Chipset*)region->userdata;
					offset -= region->base;
					return (uint8_t)((chipset->data_LTBADJ & 0x7FF) >> offset * 8);
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					Chipset* chipset = (Chipset*)region->userdata;
					offset -= region->base;
					chipset->data_LTBADJ = (chipset->data_LTBADJ & (~(0xFF << offset * 8))) | (data << offset * 8);
					chipset->data_LTBADJ &= 0x7FF;
					if (chipset->data_LTBADJ != 0)
						chipset->LSCLKThresh = (chipset->LSCLKFreq * (1 + 2097152 / (short)chipset->data_LTBADJ)) / chipset->emulator.GetCyclesPerSecond();
					else
						chipset->LSCLKThresh = 0;
				},
				emulator);
		}
		else {
			region_FCON.Setup(
				0xF00A, 1, "ClockGenerator/FCON", this, [](MMURegion* region, size_t) {
					Chipset* chipset = (Chipset*)region->userdata;
					return chipset->data_FCON; }, [](MMURegion* region, size_t, uint8_t data) {
						Chipset* chipset = (Chipset*)region->userdata;
						uint8_t OSCLK = (data & 0x70) >> 4;
						chipset->data_FCON = data & 0x73;
						chipset->ClockDiv = static_cast<int>(std::pow(2, OSCLK == 0 ? OSCLK : OSCLK - 1));
						chipset->LSCLKMode = (chipset->data_FCON & 0x03) == 1 ? true : false; }, emulator);
			region_LTBR.Setup(
				0xF00C, 1, "TimerBaseCounter/LTBR", this, [](MMURegion* region, size_t) {
					Chipset* chipset = (Chipset*)region->userdata;
					return chipset->data_LTBR; }, [](MMURegion* region, size_t, uint8_t data) {
						Chipset* chipset = (Chipset*)region->userdata;
						chipset->data_LTBR = 0;
						chipset->LTBCReset = true;
						chipset->LSCLKTick = true;
						chipset->LSCLKTickCounter = 0;
						chipset->LSCLKTimeCounter = 0;
						chipset->LSCLKFreqAddition = 0; }, emulator);
			region_HTBR.Setup(
				0xF00D, 1, "ClockGenerator/HTBR", this, [](MMURegion* region, size_t) {
					Chipset* chipset = (Chipset*)region->userdata;
					return chipset->data_HTBR; }, [](MMURegion* region, size_t, uint8_t data) {
						Chipset* chipset = (Chipset*)region->userdata;
						chipset->data_HTBR = 0;
						chipset->HSCLK_output = 0xFF;
						chipset->HTBCReset = true;
						chipset->HSCLKTick = true;
						chipset->HSCLKTickCounter = 0; }, emulator);
			region_LTBADJ.Setup(
				0xF006, 2, "TimerBaseCounter/LTBADJ", this, [](MMURegion* region, size_t offset) {
					Chipset* chipset = (Chipset*)region->userdata;
					offset -= region->base;
					return (uint8_t)((chipset->data_LTBADJ & 0x7FF) >> offset * 8); }, [](MMURegion* region, size_t offset, uint8_t data) {
						Chipset* chipset = (Chipset*)region->userdata;
						offset -= region->base;
						chipset->data_LTBADJ = (chipset->data_LTBADJ & (~(0xFF << offset * 8))) | (data << offset * 8);
						chipset->data_LTBADJ &= 0x7FF;
						if (chipset->data_LTBADJ != 0)
							chipset->LSCLKThresh = (chipset->LSCLKFreq * (1 + 2097152 / (short)chipset->data_LTBADJ)) / chipset->emulator.GetCyclesPerSecond();
						else
							chipset->LSCLKThresh = 0; }, emulator);
		}
	}

	void Chipset::GenerateTickForClock() {
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			// Both SmartView scheduling paths use the same clock domains.
			// Standby gates clocks without rewriting the firmware configuration.
			const bool high_speed = run_mode == RM_RUN || run_mode == RM_HALT;
			OSCLKTick = high_speed && (data_FCON1 & 0x06);
			if (OSCLKTick && ++HSCLKTickCounter >= ClockDiv) {
				HSCLKTickCounter = 0;
				HSCLKTick = true;
			}
			if (run_mode != RM_STOP && ++LSCLKTickCounter >= emulator.GetCyclesPerSecond() / LSCLKFreq) {
				LSCLKTickCounter = 0;
				LSCLKTick = true;
			}
			SYSCLKTick = LSCLKMode ? LSCLKTick : HSCLKTick;
			return;
		}
		// if (!real_hardware) {
		// if (++SYSCLKTickCounter >= 2) {
		//	SYSCLKTick = true;
		//	SYSCLKTickCounter = 0;
		// }
		// HSCLKTick = LSCLKTick = SYSCLKTick;
		// return;
		//}

		// Generate HSCLK Tick
		if (run_mode != RM_STOP) {
			if (++HSCLKTickCounter >= ClockDiv) {
				HSCLKTick = true;
				HSCLKTickCounter = 0;
				if (++SYSCLKTickCounter >= 2) {
					SYSCLKTick = true;
					SYSCLKTickCounter = 0;
				}
				if (HTBCReset) {
					HTBCReset = false;
				}
				else {
					HSCLK_output = 0;
					if (++HSCLKTimeCounter >= HTBROutputCount) {
						data_HTBR++;
						HSCLK_output = (data_HTBR - 1) & (~data_HTBR);
						HSCLKTimeCounter = 0;
					}
				}
			}
		}

		// Generate LSCLK Tick
		if (LSCLKMode) {
			if (++LSCLKTickCounter >= emulator.GetCyclesPerSecond() / LSCLKFreq + LSCLKFreqAddition) {
				LSCLKTick = true;
				LSCLKTickCounter = 0;
				if (LSCLKFreqAddition != 0) {
					LSCLKFreqAddition = 0;
				}
				if (LSCLKThresh > 0) {
					if (++LSCLKTimeCounter >= LSCLKThresh)
						LSCLKFreqAddition = 1;
				}
				else if (LSCLKThresh < 0) {
					if (++LSCLKTimeCounter >= -LSCLKThresh)
						LSCLKFreqAddition = -1;
				}
			}
		}
	}

	void Chipset::ResetClockGenerator() {
		const bool ti = emulator.hardware_id == HW_TI_MATH_PRINT;
		data_FCON = ti ? 0x13 : 0;
		data_FCON1 = ti ? 0x03 : 0;
		data_LTBR = 0;
		data_HTBR = 0;
		LSCLK_output = 0;
		HSCLK_output = 0;
		data_LTBADJ = 0;

		ClockDiv = ti ? 8 : 1;
		LSCLKMode = false;

		LSCLKTick = false;
		HSCLKTick = false;
		SYSCLKTick = false;
		OSCLKTick = false;
		standby_wake_ticks = 0;
		LTBCReset = false;
		HTBCReset = false;

		LSCLKTickCounter = 0;
		LSCLKTimeCounter = 0;
		LSCLKFreqAddition = 0;
		LSCLKThresh = 0;
		HSCLKTickCounter = 0;
		HSCLKTimeCounter = 0;
		SYSCLKTickCounter = 0;
	}

	void Chipset::DestructClockGenerator() {
		region_FCON.Kill();
		region_LTBR.Kill();
		region_LTBADJ.Kill();
		if (emulator.hardware_id == HW_TI_MATH_PRINT)
			region_FCON1.Kill();
		else
			region_HTBR.Kill();
	}

	void Chipset::ConstructPeripherals() {
		if (IsEpsFamily(emulator.hardware_id) || emulator.hardware_id == HW_TI_MULTI_VIEW) {
			peripherals.push_front(CreateScreen(emulator));
			peripherals.push_front(CreateKeyboard(emulator));
			return;
		}
		// Only tested on fx-991cnx
		if (emulator.hardware_id != HW_TI_MATH_PRINT) {
			BLKCON_mask = emulator.hardware_id == HW_CLASSWIZ ? 0x1F : 0xFF;
			region_BLKCON.Setup(
				0xF028, 1, "Chipset/BLKCON0", this, [](MMURegion* region, size_t) {
					Chipset* chipset = (Chipset*)region->userdata;
					return (uint8_t)(chipset->data_BLKCON & chipset->BLKCON_mask); }, [](MMURegion* region, size_t, uint8_t data) {
						Chipset* chipset = (Chipset*)region->userdata;
						data &= chipset->BLKCON_mask;
						chipset->data_BLKCON = data;
						for (auto peripheral : chipset->peripherals) {
							int block_bit = peripheral->block_bit;
							if (block_bit == -1)
								continue;
							if ((1 << block_bit) > chipset->BLKCON_mask)
								PANIC("Invalid BLKCON0 bit %d\n", block_bit);
							if (data & (1 << block_bit))
								peripheral->Uninitialise();
							else
								peripheral->Initialise();
						} }, emulator);
		}

		ioport = new IOPorts(emulator);
		EXIhandle = new ExternalInterrupts(emulator);
		if (emulator.hardware_id != HW_TI_MATH_PRINT) {
			peripherals.push_front(ioport);
			peripherals.push_front(EXIhandle);
		}
		peripherals.push_front(CreateRomWindow(emulator));
		peripherals.push_front(CreateBatteryBackedRAM(emulator));
		peripherals.push_front(CreateScreen(emulator));
		peripherals.push_front(CreateKeyboard(emulator));
		peripherals.push_front(CreateStbCtrl(emulator));
		peripherals.push_front(CreateMiscellaneous(emulator));
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			peripherals.push_front(CreateTimer(emulator));
			peripherals.push_front(CreateWatchdog(emulator));
			peripherals.push_front(CreateTimerBaseCounter(emulator));
			peripherals.push_front(CreateML620Ports(emulator));
		}
		else {
			peripherals.push_front(CreateTimer(emulator));
			if (emulator.hardware_id != HW_FX_5800P) // 0x100000
				peripherals.push_front(CreatePowerSupply(emulator));
			if (emulator.hardware_id == HW_FX_5800P)
				peripherals.push_front(CreateFx5800Flash(emulator));
			if (emulator.hardware_id == HW_CLASSWIZ_II) {
				peripherals.push_front(CreateUart(emulator));
			}
			peripherals.push_front(CreateBuzzerDriver(emulator));
			peripherals.push_front(CreateTimerBaseCounter(emulator));
			peripherals.push_front(CreateRtc(emulator));
			peripherals.push_front(CreateWatchdog(emulator));
			if (emulator.hardware_id == HW_CLASSWIZ_II) {
				peripherals.push_front(CreateBcdCalc(emulator));
				peripherals.push_front(CreateSpi(emulator));
			}
			if (emulator.hardware_id == HW_CLASSWIZ)
				peripherals.push_front(CreateFlash(emulator));
		}
		// auto spi = QueryInterface<ISpiProvider>();
		// if (spi)
		//	new FakeSdCard(spi);
	}

	void Chipset::DestructPeripherals() {
		if (!IsEpsFamily(emulator.hardware_id) && emulator.hardware_id != HW_TI_MULTI_VIEW &&
			emulator.hardware_id != HW_TI_MATH_PRINT)
			region_BLKCON.Kill();

		for (auto& peripheral : peripherals) {
			peripheral->Uninitialise();
			delete peripheral;
		}
	}

	void Chipset::SetupInternals() {
		try {
			rom_data = emulator.ReadModelResource(emulator.ModelDefinition.rom_path);
		}
		catch (const std::exception& error) {
			PANIC("Failed to read ROM: %s",ModelErrorForLog(error).c_str());
		}
		if (t4x) {
			if (!t4x->LoadRom(rom_data)) PANIC("Invalid T4x ROM image\n");
			for (auto peripheral : peripherals) peripheral->Initialise();
			return;
		}
		if (IsEpsFamily(emulator.hardware_id)) {
			const auto rom_format = UnpackedEpsRom(emulator.ModelDefinition) ? Eps6800RomFormat::UnpackedNibbles :
				Eps6800RomFormat::PackedLittleEndian;
			if (!epscpu || !epscpu->LoadRom(rom_data, rom_format))
				PANIC("Invalid EPS6800 ROM for configured format %s\n", Eps6800RomFormatName(rom_format));
			if (!emulator.ModelDefinition.flash_path.empty()) {
				try {
					flash_data = emulator.ReadModelResource(emulator.ModelDefinition.flash_path);
				}
				catch (const std::exception& error) {
					PANIC("Failed to read EPS flash: %s",ModelErrorForLog(error).c_str());
				}
				if (flash_data.size() < EpsFlashBytes)
					PANIC("Invalid EPS flash size %zu (expected at least %zu bytes)\n",
						flash_data.size(), EpsFlashBytes);
				flash_data.resize(EpsFlashBytes);
				if (!epscpu->LoadFlash(flash_data))
					PANIC("Failed to load EPS flash image\n");
			}
			if (emulator.storage == Emulator::Storage::ModelFiles && emulator.HasModelResource("ram.dmp")) {
				try {
					const auto saved_ram = emulator.ReadModelResource("ram.dmp");
					if (!epscpu->ImportRam(saved_ram))
						logger::Warn("EPS","Ignoring ram.dmp with unsupported size %zu",saved_ram.size());
					else
						logger::Info("EPS","RAM image loaded from ram.dmp");
				}
				catch (const std::exception& error) {
					logger::Warn("EPS","Failed to load RAM image: %s",ModelErrorForLog(error).c_str());
				}
			}
#ifndef __EMSCRIPTEN__
			eps_ram_save_thread_stop = false;
			eps_ram_save_thread = std::thread([this] {
				std::unique_lock lock(eps_ram_save_thread_mutex);
				while (!eps_ram_save_thread_stop) {
					if (eps_ram_save_thread_cv.wait_for(
							lock,
							std::chrono::milliseconds(EPS_RAM_SAVE_INTERVAL_MS),
							[this] { return eps_ram_save_thread_stop; }))
						break;
					lock.unlock();
					PersistEpsRam();
					lock.lock();
				}
			});
		#endif
			for (auto& peripheral : peripherals)
				peripheral->Initialise();
			// The EPS core owns CPU-visible memory, but the debugger and plugins
			// still discover their memory bridge through the project MMU object.
			mmu.SetupInternals();
			return;
		}
		if (emulator.hardware_id == HW_FX_5800P) {
			if (emulator.ModelDefinition.flash_path.empty())
				PANIC("FX-5800P requires a separate flash image\n");
			try {
				flash_data = emulator.ReadModelResource(emulator.ModelDefinition.flash_path);
			}
			catch (const std::exception& error) {
				PANIC("Failed to read flash: %s",ModelErrorForLog(error).c_str());
			}
			if (flash_data.size() != Fx5800PFlashBytes)
				PANIC("Invalid FX-5800P flash size %zu (expected %zu bytes)\n",
					flash_data.size(), Fx5800PFlashBytes);
			//memset(&flash_data[0x20000], 0xff, 0x10000); // TODO: check clear ram flag
			//memset(&flash_data[0x30000], 0, 0x8000);
			//memset(&flash_data[0x38000], 0xff, 0x8000);
			//flash_data[0x37FFE] = 0xff;
			//flash_data[0x37FFF] = 0x44;
		}
#ifndef TEST_BUILD
		{
			auto ri = rom_info(rom_data, flash_data);
			if (ri.ok) {
				auto res = (ri.real_sum == ri.desired_sum);
				logger::Info("Chipset","Model:       %.8s",ri.ver);
				logger::Info("Chipset","CalcID:      %llx",rom_calc_id(ri));
				logger::Info("Chipset","Target SUM:  %02x ,Calculated SUM: %02x (ROM checksum %s)",
					static_cast<unsigned>(ri.desired_sum),static_cast<unsigned>(ri.real_sum),res?"matched":"did not match");
				if (res != real_hardware)
					logger::Warn("Chipset","SUM %s! (differs from the configured hardware mode)",res?"OK":"NG");
			}
		}
#endif
		GetRamSize(emulator.hardware_id);
		for (auto& peripheral : peripherals)
			peripheral->Initialise();

		ConstructInterruptSFR();
		ConstructClockGenerator();

		cpu.SetupInternals();
		mmu.SetupInternals();
	}

	void Chipset::Reset() {
		tiWait.cancel();
		tiKey = 0;
		if (t4x) {
			emulator.debugEvents.reset.Emit(*this);
			t4x->Reset();
			for (auto peripheral : peripherals) peripheral->Reset();
			run_mode = RM_RUN;
			return;
		}
		if (IsEpsFamily(emulator.hardware_id)) {
			emulator.debugEvents.reset.Emit(*this);
			for (auto& peripheral : peripherals)
				peripheral->Reset();
			epscpu->Reset();
			run_mode = RM_RUN;
			emulator.qr_code.Reset(false);
			return;
		}
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			std::fill_n(interrupts_active, INT_COUNT, false);
			pending_interrupt_count = 0;
		}
		ResetInterruptSFR();
		isMIBlocked = false;

		ResetClockGenerator();

		SegmentAccess = false;
		data_BLKCON = 0;

		emulator.debugEvents.reset.Emit(*this);

		for (auto& peripheral : peripherals)
			peripheral->Reset();
		cpu.Reset();

		interrupts_active[INT_RESET] = true;
		pending_interrupt_count = 1;

		run_mode = RM_RUN;
		emulator.qr_code.Reset(false);
	}

	void Chipset::Break() {
		if (t4x) { emulator.SetPaused(true); return; }
		if (IsEpsFamily(emulator.hardware_id)) {
			InterruptEventArgs iea{};
			iea.index = INT_BREAK;
			emulator.debugEvents.breakpoint.Emit(*this, iea);
			if (!iea.handled && epscpu)
				epscpu->RequestBreak();
			return;
		}
		if (cpu.GetExceptionLevel() > 1) {
			Reset();
			return;
		}

		InterruptEventArgs iea{};
		iea.index = INT_BREAK;
		emulator.debugEvents.breakpoint.Emit(*this, iea);
		if (iea.handled)
			return;

		if (interrupts_active[INT_BREAK])
			return;
		interrupts_active[INT_BREAK] = true;
		pending_interrupt_count++;
	}

	void Chipset::Halt() {
		EnterStandby(RM_HALT);
	}

	void Chipset::DeepHalt() {
		EnterStandby(RM_DEEP_HALT);
	}

	void Chipset::HaltH() {
		if (!LSCLKMode) EnterStandby(RM_HALT_H);
	}

	bool Chipset::HasWakeRequest(RunMode mode) const {
		const uint64_t wake_mask = mode == RM_STOP ? (data_int_mask & 0xFF00) : (data_int_mask | uint64_t{1});
		return (data_int_pending & wake_mask) != 0 ||
			interrupts_active[INT_RESET] || interrupts_active[INT_BREAK] || interrupts_active[INT_EMULATOR];
	}

	void Chipset::EnterStandby(RunMode mode) {
		// An already enabled request inhibits standby, independently of MIE.
		if (emulator.hardware_id == HW_TI_MATH_PRINT && HasWakeRequest(mode)) return;
		standby_wake_ticks = 0;
		run_mode = mode;
	}

	bool Chipset::AdvanceStandbyWake() {
		if (run_mode == RM_RUN) return true;
		if (!standby_wake_ticks) {
			if (!HasWakeRequest(run_mode)) return false;
			// Q416A/Q418A RC reference: DEEP-HALT waits 23 LSCLK
			// cycles + 256 OSCLK + 2 OSCLK; HALT-H takes ~70 us.
			// TI silicon and PLL/crystal restart timing are not confirmed.
			const uint64_t rate = emulator.GetCyclesPerSecond();
			if (run_mode == RM_DEEP_HALT || run_mode == RM_STOP) {
				const unsigned low_cycles = run_mode == RM_STOP ? 43 : 23;
				standby_wake_ticks = (low_cycles * rate + LSCLKFreq - 1) / LSCLKFreq + (LSCLKMode ? 0 : 258);
			}
			else if (run_mode == RM_HALT_H)
				standby_wake_ticks = (70 * rate + 999999) / 1000000;
			else
				standby_wake_ticks = 1;
		}
		if (--standby_wake_ticks) return false;
		run_mode = RM_RUN;
		return true;
	}

	void Chipset::Stop() {
		EnterStandby(RM_STOP);
		emulator.qr_code.HandleStop(emulator);
	}

	bool Chipset::GetRunningState() {
		if (run_mode == RM_RUN)
			return true;
		return false;
	}

	void Chipset::RaiseEmulator() {
		if (interrupts_active[INT_EMULATOR])
			return;
		interrupts_active[INT_EMULATOR] = true;
		pending_interrupt_count++;
	}

	void Chipset::RequestNonmaskable() {
		SetInterruptPendingSFR(INT_NONMASKABLE, true);
		if (emulator.hardware_id == HW_TI_MATH_PRINT || (data_int_mask & 1))
			RaiseNonmaskable();
	}

	void Chipset::RaiseNonmaskable() {

		InterruptEventArgs iea{};
		iea.index = INT_MASKABLE;
		emulator.debugEvents.interrupt.Emit(*this, iea);
		if (iea.handled)
			return;

		if (interrupts_active[INT_NONMASKABLE])
			return;
		interrupts_active[INT_NONMASKABLE] = true;
		pending_interrupt_count++;
	}

	void Chipset::ResetNonmaskable() {
		if (!interrupts_active[INT_NONMASKABLE])
			return;
		interrupts_active[INT_NONMASKABLE] = false;
		pending_interrupt_count--;
	}

	void Chipset::RaiseMaskable(size_t index) {
		if (index < INT_MASKABLE || index >= INT_SOFTWARE)
			logger::Warn("Chipset","Invalid maskable interrupt index %zu",index);

		InterruptEventArgs iea{};
		iea.index = static_cast<uint8_t>(index); // this conversion is guaranteed
		emulator.debugEvents.interrupt.Emit(*this, iea);
		if (iea.handled)
			return;

		if (interrupts_active[index])
			return;

		interrupts_active[index] = true;
		pending_interrupt_count++;
	}

	void Chipset::ResetMaskable(size_t index) {
		if (index < INT_MASKABLE || index >= INT_SOFTWARE)
			logger::Warn("Chipset","Invalid maskable interrupt index %zu",index);
		if (!interrupts_active[index])
			return;
		interrupts_active[index] = false;
		pending_interrupt_count--;
	}

	void Chipset::RaiseSoftware(size_t index) {
		if (emulator.ModelDefinition.hardware_id == HW_TI_MATH_PRINT) {
			// ER0, not a firmware-specific RAM address, identifies the SWI
			// display payload. Leave real hardware exception handling intact.
			if (index == 4 || (index == 1 && !emulator.ModelDefinition.real_hardware)) {
				if (auto* display = QueryInterface<ITiSvDisplay>()) {
					const uint16_t address = static_cast<uint16_t>(cpu.reg_r[0]) |
						(static_cast<uint16_t>(cpu.reg_r[1]) << 8);
					if (index == 4) {
						uint32_t status = 0;
						for (unsigned i = 0; i < 4; ++i)
							status |= uint32_t(mmu.ReadData(static_cast<uint16_t>(address + i), false)) << (i * 8);
						display->SetTiSvStatus(status);
					}
					else {
						std::array<uint8_t, ITiSvDisplay::FrameBytes> frame{};
						for (size_t i = 0; i < frame.size(); ++i)
							frame[i] = mmu.ReadData(static_cast<uint16_t>(address + i), false);
						display->SetTiSvFrame(frame);
					}
				}
			}
			if ((tiDiagMode || !emulator.ModelDefinition.real_hardware) && index == 0x02) {
				// Yield to the worker between execution batches so a queued key can
				// complete this software interrupt without blocking other commands.
				cpu.reg_r[1] = 0;
				cpu.reg_r[0] = tiKey;
				if (!tiKey) tiWait.begin(platform::Milliseconds());
				tiKey = 0;
				return;
			}
			if (!emulator.ModelDefinition.real_hardware) {
				emulator.chipset.cpu.reg_r[1] = 0;
				emulator.chipset.cpu.reg_r[0] = 0;
				return;
			}
		}
		index += 0x40;
		if (interrupts_active[index])
			return;
		interrupts_active[index] = true;
		pending_interrupt_count++;
	}

	void Chipset::AcceptInterrupt() {
		size_t old_exception_level = cpu.GetExceptionLevel();

		size_t index = 0;
		bool acceptable = true;
		// * Reset has priority over everything.
		if (interrupts_active[INT_RESET])
			index = INT_RESET;
		// * Software interrupts are immediately accepted.
		if (!index)
			for (size_t ix = INT_SOFTWARE; ix != INT_COUNT; ++ix)
				if (interrupts_active[ix]) {
					if (old_exception_level > 1)
						logger::Debug("Chipset","Software interrupt while exception level was greater than 1"); // test on real hardware shows that SWI seems to be raised normally when ELEVEL=2
					index = ix;
					break;
				}
		// * No need to check the old exception level as NMICI has an exception level of 3.
		if (!index && interrupts_active[INT_EMULATOR])
			index = INT_EMULATOR;
		// * No need to check the old exception level as BRK initiates a reset if
		//   the currect exception level is greater than 1.
		if (!index && interrupts_active[INT_BREAK])
			index = INT_BREAK;
		if (!index && interrupts_active[INT_NONMASKABLE]) {
			index = INT_NONMASKABLE;
			if (old_exception_level > 2) {
				acceptable = false;
			}
		}
		if (!index) {
			for (size_t ix = INT_MASKABLE; ix != INT_SOFTWARE; ++ix) {
				if (interrupts_active[ix]) {
					index = ix;
					if (old_exception_level > 1) {
						acceptable = false;
					}
					break;
				}
			}
		}

		size_t exception_level;
		switch (index) {
		case INT_RESET:
			exception_level = 0;
			break;

		case INT_BREAK:
		case INT_NONMASKABLE:
			exception_level = 2;
			break;

		case INT_EMULATOR:
			exception_level = 3;
			break;

		default:
			exception_level = 1;
			break;
		}

		if (index >= INT_MASKABLE && index < INT_SOFTWARE) {
			if (cpu.GetMasterInterruptEnable() && acceptable && (!isMIBlocked)) {
				SetInterruptPendingSFR(index, false);
				cpu.Raise(exception_level, emulator.hardware_id == HW_TI_MATH_PRINT ? index - managed_interrupt_base : index);

				interrupts_active[index] = false;
				pending_interrupt_count--;
			}
		}
		else if (index == INT_NONMASKABLE) {
			if (acceptable) {
				cpu.Raise(exception_level, index);
				SetInterruptPendingSFR(INT_NONMASKABLE, false);
				interrupts_active[index] = false;
				pending_interrupt_count--;
			}
		}
		else {
			cpu.Raise(exception_level, index);
			interrupts_active[index] = false;
			pending_interrupt_count--;
		}

		if (emulator.hardware_id != HW_TI_MATH_PRINT) run_mode = RM_RUN;
	}

	bool Chipset::GetInterruptPendingSFR(size_t index) {
		return data_int_pending & (static_cast<unsigned long long>(1) << (index - managed_interrupt_base));
	}

	void Chipset::SetInterruptPendingSFR(size_t index, bool val) {
		if (val)
			data_int_pending |= (static_cast<unsigned long long>(1) << (index - managed_interrupt_base));
		else
			data_int_pending &= ~(static_cast<unsigned long long>(1) << (index - managed_interrupt_base));
	}

	void Chipset::InputToPort(int port, int pin, bool value) {
		if (port == 0) {
			if (pin < 1 || pin > 3)
				PANIC("Trying to input to invalid pin %d of Port0!", pin);
			UserInput_level_Port0[pin - 1] = value;
			UserInput_state_Port0[pin - 1] = true;
			ioport->AcceptInput(0, pin - 1);
		}
		else if (port == 1) {
			if (pin < 0 || pin > 6)
				PANIC("Trying to input to invalid pin %d of Port1!", pin);
			UserInput_level_Port1[pin] = value;
			UserInput_state_Port1[pin] = true;
			ioport->AcceptInput(1, pin);
		}
		else {
			PANIC("Trying to input to invalid port %d!", port);
		}
	}

	void Chipset::RemovePortInput(int port, int pin) {
		if (port == 0) {
			if (pin < 1 || pin > 3)
				PANIC("Trying to remove input from invalid pin %d of Port0!", pin);
			UserInput_level_Port0[pin - 1] = false;
			UserInput_state_Port0[pin - 1] = false;
			ioport->AcceptInput(0, pin - 1);
		}
		else if (port == 1) {
			if (pin < 0 || pin > 6)
				PANIC("Trying to remove input from invalid pin %d of Port1!", pin);
			UserInput_level_Port1[pin] = false;
			UserInput_state_Port1[pin] = false;
			ioport->AcceptInput(1, pin);
		}
		else {
			PANIC("Trying to remove input from invalid port %d!", port);
		}
	}

	void Chipset::Tick() {
		if (t4x) {
			if (run_mode == RM_RUN) StepTiMultiView();
			return;
		}
		if (IsEpsFamily(emulator.hardware_id)) {
			if (run_mode == RM_RUN && RunEpsFrame())
				emulator.SetPaused(true);
			return;
		}
		TickNx();
	}

	bool Chipset::TickNx() {
		if (tiWait.pending()) {
			if (!tiWait.ready(tiKey, platform::Milliseconds())) return false;
			cpu.reg_r[0] = tiKey;
			tiKey = 0;
			tiWait.cancel();
		}
		const bool ti = emulator.hardware_id == HW_TI_MATH_PRINT;
		if (real_hardware || ti) {
			GenerateTickForClock();

			for (auto& peripheral : peripherals) {
				switch (peripheral->clock_type) {
				case CLOCK_UNDEFINED:
					peripheral->Tick();
					break;
				case CLOCK_LSCLK:
					if (LTBCReset)
						peripheral->ResetLSCLK();
					if (LSCLKTick)
						peripheral->Tick();
					break;
				case CLOCK_HSCLK:
					if (HSCLKTick)
						peripheral->Tick();
					break;
				case CLOCK_SYSCLK:
					if (SYSCLKTick)
						peripheral->Tick();
					break;
				default:
					break;
				}
			}
		}
		else {
			for (auto& peripheral : peripherals) {
				switch (peripheral->clock_type) {
				case CLOCK_UNDEFINED:
				case CLOCK_HSCLK:
				case CLOCK_SYSCLK:
					peripheral->Tick();
					break;
				default:
					break;
				}
			}
			HSCLKTick = SYSCLKTick = true;
		}

		const bool awake = !ti || AdvanceStandbyWake();
		if (pending_interrupt_count && awake) {
			AcceptInterrupt();
			for (auto peripheral : peripherals)
				peripheral->TickAfterInterrupts();
		}

		const bool dispatched = run_mode == RM_RUN && SYSCLKTick && cpu.cpu_run_stat;
		if (dispatched)
			cpu.Next();

		LSCLKTick = false;
		LTBCReset = false;
		HSCLKTick = false;
		SYSCLKTick = false;
		OSCLKTick = false;
		return dispatched;
	}

	void Chipset::RunTiMultiViewFrame() {
		if (run_mode == RM_RUN)
			StepTiMultiView(T4xCore::InstructionsPerMillisecond);
	}
	bool Chipset::StepTiMultiView(unsigned instructions) {
		const std::lock_guard execution_lock(emulator.access_mx);
		try {
			t4x->EnableFunctionEvents(emulator.debugEvents.t4x_call.HasSubscribers() || emulator.debugEvents.t4x_returned.HasSubscribers());
			t4x->RunBatch(instructions);
			for (const auto& event : t4x->TakeFunctionEvents()) {
				StandaloneFunctionEventArgs args{{event.frame.pc, event.frame.lr}, event.registers, event.backtrace};
				if (event.call) { emulator.debugEvents.t4x_call.Emit(args); }
				else { emulator.debugEvents.t4x_returned.Emit(args); }
			}
			if (t4x->LastDebugStop().stopped()) emulator.SetPaused(true);
			return true;
		}
		catch (const std::exception& error) {
			logger::Warn("T4x","Execution fault at PC=%04X: %s",static_cast<unsigned>(t4x->ProgramCounter()),error.what());
			emulator.SetPaused(true);
			return false;
		}
	}

	bool Chipset::RunEpsFrame(uint32_t idle_timer_cycles) {
		const std::lock_guard execution_lock(emulator.access_mx);
		if (IsEpsFamily(emulator.hardware_id) && run_mode == RM_RUN && epscpu)
			return epscpu->RunFrame(idle_timer_cycles);
		return false;
	}

	void Chipset::EmulatorTick() {
		const std::lock_guard execution_lock(emulator.access_mx);
		if (emulator.hardware_id == HW_TI_MATH_PRINT) return;
		for (auto& peripheral : peripherals) {
			switch (peripheral->clock_type) {
			case CLOCK_LSCLK:
			case CLOCK_EMUCLK:
				peripheral->Tick();
				break;
			default:
				break;
			}
		}
	}

	void Chipset::HostTick(std::uint64_t now) {
		const std::lock_guard execution_lock(emulator.access_mx);
		for (auto* peripheral : peripherals)
			peripheral->HostTick(now);
	}

#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
    void Chipset::PersistStorage() {
        const std::lock_guard execution_lock(emulator.access_mx);
        for (auto* peripheral:peripherals) peripheral->PersistStorage();
        PersistEpsRam();
    }
#endif

    void Chipset::SaveStateAll(std::ostream& os) {
		const std::lock_guard execution_lock(emulator.access_mx);
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			Binary::Write(os, uint32_t{0x53560002});
			TransferTiState([&](auto&... fields) { (Binary::Write(os, fields), ...); });
		}
		if (t4x) {
			t4x->SaveState(os);
			for (auto* peripheral : peripherals)
				if (peripheral->QueryInterface(typeid(IScreenFrameProvider).name())) peripheral->SaveState(os);
			return;
		}
		if (IsEpsFamily(emulator.hardware_id)) {
			epscpu->SaveState(os);
			return;
		}
		for (auto& peripheral : peripherals)
			peripheral->SaveState(os);
		Binary::Write(os, cpu.reg_r);
		Binary::Write(os, cpu.reg_cr);
		Binary::Write(os, cpu.reg_psw);
		Binary::Write(os, cpu.reg_pc);
		Binary::Write(os, cpu.reg_csr);
		Binary::Write(os, cpu.reg_epsw);
		Binary::Write(os, cpu.reg_elr);
		Binary::Write(os, cpu.reg_ecsr);
		Binary::Write(os, cpu.reg_sp);
		Binary::Write(os, cpu.reg_ea);
		Binary::Write(os, cpu.reg_dsr);
	}

	void Chipset::LoadStateAll(std::istream& is) {
		const std::lock_guard execution_lock(emulator.access_mx);
		// A partial peripheral restore must not leave the CPU and LCD at
		// different times, including when importing a different model's file.
		std::ostringstream backup(std::ios::binary);
		SaveStateAll(backup);
		try {
			LoadStateUnchecked(is);
			if (!is || is.rdbuf()->in_avail() > 0) throw std::runtime_error("Snapshot layout mismatch");
		}
		catch (...) {
			std::istringstream restore(backup.str(), std::ios::binary);
			LoadStateUnchecked(restore);
			throw;
		}
	}

	void Chipset::LoadStateUnchecked(std::istream& is) {
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			uint32_t version = 0;
			Binary::Read(is, version);
			if (!is || version != 0x53560002) throw std::runtime_error("Unsupported SmartView snapshot version");
			const auto read_bool = [&](bool& value) {
				uint8_t byte = 0;
				Binary::Read(is, byte);
				if (!is || byte > 1) throw std::runtime_error("Invalid SmartView boolean state");
				value = byte != 0;
			};
			const auto read_field = [&](auto& field) {
				using T = std::remove_reference_t<decltype(field)>;
				if constexpr (std::is_same_v<T, bool>) read_bool(field);
				else if constexpr (std::is_array_v<T> && std::is_same_v<std::remove_extent_t<T>, bool>)
					for (auto& value : field) read_bool(value);
				else Binary::Read(is, field);
			};
			TransferTiState([&](auto&... fields) { (read_field(fields), ...); });
			tiWait.cancel(); // A host-clock deadline must never survive a restore.
			if (!is || run_mode < RM_STOP || run_mode > RM_HALT_H ||
				pending_interrupt_count != std::count(std::begin(interrupts_active), std::end(interrupts_active), true) ||
				ClockDiv < 1 || ClockDiv > 32 || (ClockDiv & (ClockDiv - 1)))
				throw std::runtime_error("Invalid SmartView chipset state");
			// Loading state must not raise new requests through SetEnabled().
			for (size_t i = 0; i < EffectiveMICount; ++i)
				MaskableInterrupts[i].enabled = data_int_mask & (uint64_t{1} << (i + 1));
		}
		if (t4x) {
			t4x->LoadState(is);
			for (auto* peripheral : peripherals)
				if (peripheral->QueryInterface(typeid(IScreenFrameProvider).name())) peripheral->LoadState(is);
			return;
		}
		if (IsEpsFamily(emulator.hardware_id)) {
			epscpu->LoadState(is);
			return;
		}
		for (auto& peripheral : peripherals)
			peripheral->LoadState(is);
		Binary::Read(is, cpu.reg_r);
		Binary::Read(is, cpu.reg_cr);
		Binary::Read(is, cpu.reg_psw);
		Binary::Read(is, cpu.reg_pc);
		Binary::Read(is, cpu.reg_csr);
		Binary::Read(is, cpu.reg_epsw);
		Binary::Read(is, cpu.reg_elr);
		Binary::Read(is, cpu.reg_ecsr);
		Binary::Read(is, cpu.reg_sp);
		Binary::Read(is, cpu.reg_ea);
		Binary::Read(is, cpu.reg_dsr);
	}
} // namespace casioemu
