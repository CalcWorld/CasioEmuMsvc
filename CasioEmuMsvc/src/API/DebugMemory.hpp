#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/CodeAddressMap.hpp"
#include "Chipset/ModelFirmware.hpp"
#include "Chipset/MMU.hpp"
#include "Chipset/T4xCore.hpp"
#include "Chipset/ePSCpu.h"
#include "DebugConstraints.hpp"
#include "Models.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string_view>
#include <span>
#include <vector>

namespace casioemu {

struct DebugMemorySpace {
	const char* name;
	std::size_t base, size;
	int bits;
	bool mapped;
};

inline constexpr uint32_t kEpsFlashBaseWord=EpsMaximumRomWords;
inline constexpr size_t kEpsFlashBaseByte=kEpsFlashBaseWord*2;

inline size_t EpsRomImageBytes(const Chipset& chip) {
	return chip.epscpu->RomFormat()==Eps6800RomFormat::UnpackedNibbles?chip.rom_data.size()/2:chip.rom_data.size();
}

inline std::vector<DebugMemorySpace> DebugMemorySpaces(Emulator& emu) {
	auto& chip = emu.chipset;
	if (chip.t4x) return {{"Registers",0,64,4,true},{"WRAM",256,1024,4,true},
		{"DRAM",4096,4096,8,true},{"Rom",0,chip.rom_data.size(),8,false}};
	if (auto* e = chip.epscpu) {
		std::vector<DebugMemorySpace> spaces{{"Rom",0,EpsRomImageBytes(chip),8,false},
			{"Ram",0,e->DebugLinearMemorySize(),8,true},{"Regs",0,128,8,true},
			{"VRam",0,e->LcdRawSize(),8,false}};
		if (!chip.flash_data.empty()) spaces.push_back({"Flash",kEpsFlashBaseByte,chip.flash_data.size(),8,false});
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

inline std::vector<CodeImageRange> DebugCodeImageRanges(Emulator& emu,const std::vector<DebugMemorySpace>& spaces) {
	auto& chip=emu.chipset;
	if (!chip.t4x && !chip.epscpu)
		return NxCodeImageRanges(emu.hardware_id,chip.rom_data.size(),chip.flash_data.size(),true);
	std::vector<CodeImageRange> ranges;
	for(const auto& space:spaces) {
		const std::string_view name=space.name;
		if(space.size && (name=="Rom" || name=="Flash"))
			ranges.push_back({name=="Rom"?CodeStorage::Rom:CodeStorage::Flash,
				space.base,space.base,space.size,2});
	}
	return ranges;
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

// Native debug windows take one consistent adapter lock for a block. The
// nX MMU continues using each region's Peek, including unmapped and SFR reads.
inline void PeekDebugBytes(Chipset& chip,size_t address,std::span<uint8_t> output) {
	if (address<=std::numeric_limits<uint32_t>::max() &&
		output.size()<=uint64_t(std::numeric_limits<uint32_t>::max())-address+1) {
		if (auto* t=chip.t4x) {t->ReadDebugMemoryBlock(static_cast<uint32_t>(address),output);return;}
		if (auto* e=chip.epscpu) {e->ReadDebugMemoryBlock(static_cast<uint32_t>(address),output);return;}
	}
	for(auto& byte:output)byte=PeekDebugByte(chip,address++);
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

inline bool EditDebugImageByte(Emulator& emu, bool flash, size_t address, uint8_t value) {
	const std::lock_guard lock(emu.access_mx);
	auto& image=flash ? emu.chipset.flash_data : emu.chipset.rom_data;
	if (address>=image.size()) return false;
	if (image[address]!=value) {
		image[address]=value;
		emu.debugEvents.rom_changed.Emit();
	}
	return true;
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
		bool flash, DebugCodeByteOrder order = DebugCodeByteOrder::HighByteFirst,
		bool requireImage = false) {
	if (!chip.epscpu || address / 2 > std::numeric_limits<uint32_t>::max())
		return false;
	const auto index = static_cast<uint32_t>(address / 2);
	if (flash && address < kEpsFlashBaseByte) return false;
	const bool inImage=flash?address-kEpsFlashBaseByte<chip.flash_data.size():address<EpsRomImageBytes(chip);
	if (requireImage && !inImage) return false;
	auto& eps = *chip.epscpu;
	const auto old = eps.ReadCodeWord(index);
	const uint16_t word = IsHighCodeByte(address, order)
		? static_cast<uint16_t>((old & 0x00ff) | (uint16_t(value) << 8))
		: static_cast<uint16_t>((old & 0xff00) | value);
	if (!eps.WriteCodeWord(index,word)) return false;
	if (!inImage) return true; // A logical code write can still target an unbacked word.
	return flash?eps.WriteFlashImageWord(chip.flash_data,index-kEpsFlashBaseWord,word)
		:eps.WriteRomImageWord(chip.rom_data,index,word);
}

inline constexpr uint32_t kBitmapAddressMask = debug_constraints::bitmapAddressMask;
inline constexpr uint32_t kMaxDebugBitmapBytes = debug_constraints::bitmapMaxBytes;
inline std::vector<uint8_t> PeekDebugBitmap(Emulator& emu, uint32_t address, size_t count) {
	if (emu.chipset.t4x || count > kMaxDebugBitmapBytes || address > kBitmapAddressMask) return {};
	const std::lock_guard lock(emu.access_mx);
	std::vector<uint8_t> bytes(count);
	for (size_t done=0;done<count;) {
		const auto at=address&kBitmapAddressMask;
		const auto length=(std::min)(count-done,size_t(kBitmapAddressMask)+1-at);
		PeekDebugBytes(emu.chipset,at,std::span<uint8_t>(bytes).subspan(done,length));
		done+=length;address+=static_cast<uint32_t>(length);
	}
	return bytes;
}

} // namespace casioemu
