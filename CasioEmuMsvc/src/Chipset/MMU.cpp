#include "MMU.hpp"

#include "CPU.hpp"
#include "Chipset.hpp"
#include "CodeAddressMap.hpp"
#include "ePSCpu.h"
#include "Emulator.hpp"
#include "Core/DebugEvents.hpp"
#include "Core/RuntimeState.hpp"
#include "Logger.hpp"
#include <bit>
#include <cstring>

namespace casioemu {
	MMU::MMU(Emulator& _emulator) : emulator(_emulator) {
		segment_dispatch = new MemoryByte*[0x100];
		for (size_t ix = 0; ix != 0x100; ++ix)
			segment_dispatch[ix] = nullptr;
	}

	MMU::~MMU() {
		for (size_t ix = 0; ix != 0x100; ++ix)
			if (segment_dispatch[ix])
				delete[] segment_dispatch[ix];

		delete[] segment_dispatch;
	}

	void MMU::GenerateSegmentDispatch(size_t segment_index) {
		segment_dispatch[segment_index] = new MemoryByte[0x10000];
		for (size_t ix = 0; ix != 0x10000; ++ix) {
			segment_dispatch[segment_index][ix].region = nullptr;
		}
	}

	void MMU::SetupInternals() {
		me_mmu = this;
		real_hardware = emulator.ModelDefinition.real_hardware;
	}

	CodeImageLocation MMU::ResolveCodeImage(size_t offset,size_t width) const {
		const auto& chip=emulator.chipset;
		return ResolveNxCodeImage(emulator.hardware_id,offset,chip.rom_data.size(),
			chip.flash_data.size(),chip.SegmentAccess,chip.remap,width);
	}

	uint16_t MMU::ReadCode(size_t offset) {
		auto& chip=emulator.chipset;
		// ReadCode uses byte offsets on the legacy paths; ePS owns its words.
		if (auto* eps=chip.epscpu) return eps->ReadCodeWord(static_cast<uint32_t>(offset>>1));
		if (emulator.hardware_id==HW_CLASSWIZ_II) offset&=~size_t(1);
		// Keep the constant-width instruction fetch inline. The debugger's
		// byte-oriented ResolveCodeImage entry shares the same mapping rules.
		const auto location=ResolveNxCodeImage(emulator.hardware_id,offset,chip.rom_data.size(),
			chip.flash_data.size(),chip.SegmentAccess,chip.remap,sizeof(uint16_t));
		if(!location.backed())return location.storage==CodeStorage::Ones?0xffff:0;
		const auto& image=location.storage==CodeStorage::Rom?chip.rom_data:chip.flash_data;
		const auto at=location.offset;
		if constexpr(std::endian::native==std::endian::little) {
			uint16_t word;
			std::memcpy(&word,image.data()+at,sizeof(word));
			return word;
		} else return uint16_t(image[at])|(uint16_t(image[at+1])<<8);
	}
	uint8_t MMU::ReadData(size_t offset, bool softwareRead) {
		if (IsEpsFamily(emulator.hardware_id)) {
			if (!emulator.chipset.epscpu)
				return 0xff;
			return emulator.chipset.epscpu->ReadDebugMemory(static_cast<uint32_t>(offset));
		}
		if (emulator.chipset.cpu.reg_dsr) {
			offset = (((size_t)emulator.chipset.cpu.reg_dsr) << 16) | (offset & 0xFFFF);
		}
		// if (offset >= (1 << 24))
		//	PANIC("offset doesn't fit 24 bits\n");
#ifdef DBG
		if (offset == 0x60722) { // Debug printf

		}
		if (softwareRead) {
			MemoryEventArgs mea{};
			mea.offset = static_cast<uint32_t>(offset);
			emulator.debugEvents.read.Emit(*this, mea);
			if (mea.handled)
				return mea.value;
		}
#endif

		/*
		things about accessing unmapped segment is actually far more complex on real hardware;
		the result seems to be also affected by the next instruction,
		and not every address of a certain segment gives the same result.
		the code here only provides a simple simulation which could deal with 2 qr code errors on fx991cncw:
		1.x=an in solver,exe,page down,exe twice,then catalog;
		2.1234567890123xan in solver,exe,page down,exe,catalog,up
		*/
		if (emulator.hardware_id == HW_CLASSWIZ_II && real_hardware) {
			offset = getRealOffset(offset);
			switch (offset) {
			case 0x1000001:
				emulator.chipset.cpu.CorruptByDSR();
				return 0;
			case 0x1000002:
				return 0;
			case 0x1000003:
				return 0xFF;
			default:
				break;
			}
		}

		size_t segment_index = offset >> 16;
		size_t segment_offset = offset & 0xFFFF;
		if (emulator.hardware_id == HW_FX_5800P) {
			if (offset == 0x100000) { // TODO: this is a hack!
				return 0xff;
			}
		}

		MemoryByte* segment = segment_dispatch[segment_index];
		if (!segment) {
			logger::Debug("MMU","Unmapped read: %x",(uint32_t)offset);
			return 0;
		}

		MemoryByte& byte = segment[segment_offset];
		MMURegion* region = byte.region;

		if (!region || !region->read) {
			logger::Debug("MMU","Unmapped read: %x",(uint32_t)offset);
			return 0;
		}
		return region->read(region, offset);
	}

	void MMU::WriteData(size_t offset, uint8_t data, bool softwareWrite) {
		if (IsEpsFamily(emulator.hardware_id)) {
			if (emulator.chipset.epscpu)
				emulator.chipset.epscpu->WriteDebugMemory(static_cast<uint32_t>(offset), data);
			return;
		}
		if (emulator.chipset.cpu.reg_dsr) {
			offset = (((size_t)emulator.chipset.cpu.reg_dsr) << 16) | (offset & 0xFFFF);
		}
		// if (offset >= (1 << 24))
		//	PANIC("offset doesn't fit 24 bits\n");

#ifdef DBG
		if (offset == 0x60721) {
			std::cout << data;
			return;
		}
		if (softwareWrite) {
			MemoryEventArgs mea{};
			mea.offset = static_cast<uint32_t>(offset);
			mea.value = data;
			emulator.debugEvents.write.Emit(*this, mea);
			if (mea.handled)
				return;
		}
#endif

		size_t segment_index = offset >> 16;
		size_t segment_offset = offset & 0xFFFF;

		MemoryByte* segment = segment_dispatch[segment_index];
		if (!segment) {
			logger::Debug("MMU","Unmapped write: %x <- %x",(uint32_t)offset,(uint32_t)data);
			return;
		}

		MemoryByte& byte = segment[segment_offset];
		MMURegion* region = byte.region;
		if (!region || !region->write) {
#ifdef DBG
			logger::Debug("MMU","Unmapped write: %x <- %x",(uint32_t)offset,(uint32_t)data);
#endif
			return;
		}
		region->write(region, offset, data);
	}

	size_t MMU::getRealOffset(size_t offset) {
		size_t segment_index = offset >> 16;
		if (segment_index < 0x10)
			return offset;
		if (segment_index == 0xF0 || segment_index == 0x98)
			return 0x1000001;
		if ((segment_index & 0x07) > 5) {
			if (offset & 0x02 || !(offset & 0xFF)) {
				return 0x1000002;
			}
			else {
				return 0x1000003;
			}
		}
		return offset & 0x0FFFFF;
	}

	std::vector<MMURegion*> MMU::GetRegions() {
		return regions;
	}

	void MMU::RegisterRegion(MMURegion* region) {
		for (size_t ix = region->base; ix != region->base + region->size; ++ix) {
			if (segment_dispatch[ix >> 16][ix & 0xFFFF].region)
				PANIC("MMU region overlap at %06zX\n", ix);
			segment_dispatch[ix >> 16][ix & 0xFFFF].region = region;
		}
		regions.push_back(region);
	}

	void MMU::UnregisterRegion(MMURegion* region) {
		for (size_t ix = region->base; ix != region->base + region->size; ++ix) {
			if (!segment_dispatch[ix >> 16][ix & 0xFFFF].region)
				PANIC("MMU region double-hole at %06zX\n", ix);
			segment_dispatch[ix >> 16][ix & 0xFFFF].region = nullptr;
		}
		regions.erase(std::find(regions.begin(), regions.end(), region));
	}
} // namespace casioemu
