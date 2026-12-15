#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/MMU.hpp"
#include "Chipset/T4xCore.hpp"
#include "Chipset/ePSCpu.h"
#include "Models.h"
#include <cstdint>
#include <limits>
#include <mutex>
#include <string_view>
#include <vector>

namespace casioemu {

struct DebugMemorySpace {
	const char* name;
	std::size_t base, size;
	int bits;
	bool mapped;
};

inline std::vector<DebugMemorySpace> DebugMemorySpaces(Emulator& emu) {
	auto& chip = emu.chipset;
	if (chip.t4x) return {{"Registers",0,64,4,true},{"WRAM",256,1024,4,true},
		{"DRAM",4096,4096,8,true},{"Rom",0,chip.rom_data.size(),8,false}};
	if (auto* e = chip.epscpu) {
		std::vector<DebugMemorySpace> spaces{{"Rom",0,e->RomWordCount()*2,8,false},
			{"Ram",0,e->DebugLinearMemorySize(),8,true},{"Regs",0,128,8,true},
			{"VRam",0,e->LcdRawSize(),8,false}};
		if (!chip.flash_data.empty()) spaces.push_back({"Flash",0x30000,chip.flash_data.size(),8,false});
		return spaces;
	}
	std::vector<DebugMemorySpace> spaces{{"Rom",0,chip.rom_data.size(),8,false},
		{"Ram",GetRamBaseAddr(emu.hardware_id),GetRamEditorSize(emu.hardware_id),8,true},
		{"All",0,0x100000,8,true}};
	if (emu.hardware_id == HW_FX_5800P) {
		spaces.push_back({"PRam",0x40000,0x8000,8,true});
		spaces.push_back({"Flash",0,chip.flash_data.size(),8,false});
	}
	return spaces;
}

// Caller holding access_mx (or a single-threaded native worker) can build a
// consistent multi-byte view with these primitives. Addresses are absolute;
// inspecting an MMU region never goes through DSR or the guest's bus hooks.
inline uint8_t PeekDebugByte(Chipset& chip, size_t address) {
	if (address > std::numeric_limits<uint32_t>::max()) return 0;
	if (auto* t = chip.t4x) return t->ReadDebugMemory(static_cast<uint32_t>(address));
	if (auto* e = chip.epscpu) return e->ReadDebugMemory(static_cast<uint32_t>(address));
	auto* r = chip.mmu.DebugRegion(address);
	return r && r->read ? r->Peek(address) : 0;
}

inline bool EditDebugByte(Chipset& chip, size_t address, uint8_t value) {
	if (address > std::numeric_limits<uint32_t>::max()) return false;
	if (chip.t4x) {
		chip.WriteTiEditorMemory(static_cast<uint32_t>(address), value);
		return true;
	}
	if (auto* e = chip.epscpu) return e->WriteDebugMemory(static_cast<uint32_t>(address), value);
	auto* r = chip.mmu.DebugRegion(address);
	if (!r || !r->write || r->description.starts_with("ROM/")) return false;
	r->write(r,address,value);
	return true;
}

inline uint8_t PeekDebugByte(Emulator& emu, size_t address) {
	const std::lock_guard lock(emu.access_mx);
	return PeekDebugByte(emu.chipset, address);
}

inline bool EditDebugByte(Emulator& emu, size_t address, uint8_t value) {
	const std::lock_guard lock(emu.access_mx);
	return EditDebugByte(emu.chipset, address, value);
}

enum class DebugCodeByteOrder { HighByteFirst, LowByteFirst };
inline bool IsHighCodeByte(size_t address, DebugCodeByteOrder order) {
	return bool(address & 1) == (order == DebugCodeByteOrder::LowByteFirst);
}

inline uint8_t PeekEpsCodeByte(const ePSCPU& eps, size_t address,
		DebugCodeByteOrder order = DebugCodeByteOrder::HighByteFirst) {
	const auto word = eps.ReadCodeWord(static_cast<uint32_t>(address / 2));
	return static_cast<uint8_t>(IsHighCodeByte(address, order) ? word >> 8 : word);
}

inline bool EditEpsCodeByte(Chipset& chip, size_t address, uint8_t value,
		bool flash, DebugCodeByteOrder order = DebugCodeByteOrder::HighByteFirst) {
	if (!chip.epscpu || address / 2 > std::numeric_limits<uint32_t>::max())
		return false;
	const auto index = static_cast<uint32_t>(address / 2);
	if (flash && index < 0x18000) return false;
	auto& eps = *chip.epscpu;
	const auto old = eps.ReadCodeWord(index);
	const uint16_t word = IsHighCodeByte(address, order)
		? static_cast<uint16_t>((old & 0x00ff) | (uint16_t(value) << 8))
		: static_cast<uint16_t>((old & 0xff00) | value);
	if (!eps.WriteCodeWord(index,word)) return false;
	if (flash) eps.WriteFlashImageWord(chip.flash_data,index - 0x18000,word);
	else eps.WriteRomImageWord(chip.rom_data,index,word);
	return true;
}

inline constexpr uint32_t kBitmapAddressMask = 0xfffff;
inline constexpr uint32_t kMaxDebugBitmapBytes = 131073;
inline std::vector<uint8_t> PeekDebugBitmap(Emulator& emu, uint32_t address, size_t count) {
	if (emu.chipset.t4x || count > kMaxDebugBitmapBytes || address > kBitmapAddressMask) return {};
	const std::lock_guard lock(emu.access_mx);
	std::vector<uint8_t> bytes(count);
	for (auto& byte : bytes) byte = PeekDebugByte(emu.chipset,address++ & kBitmapAddressMask);
	return bytes;
}

} // namespace casioemu
