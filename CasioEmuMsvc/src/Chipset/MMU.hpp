#pragma once
#include "Config.hpp"

#include "MMURegion.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace casioemu
{
	class Emulator;
	struct CodeImageLocation;

	class MMU
	{
	private:
		Emulator &emulator;

		bool real_hardware;

		struct MemoryByte
		{
			MMURegion *region;
		};
		MemoryByte **segment_dispatch;
		std::vector<MMURegion*> regions;
	public:
		MMU(Emulator &emulator);
		~MMU();
		void SetupInternals();
		void GenerateSegmentDispatch(size_t segment_index);
		uint16_t ReadCode(size_t offset);
		// Resolve an exact debugger byte address through the current nX mapping.
		// ReadCode additionally aligns the instruction word where required.
		CodeImageLocation ResolveCodeImage(size_t offset,size_t width=1) const;
		uint8_t ReadData(size_t offset, bool softwareRead = true);
		void WriteData(size_t offset, uint8_t data, bool softwareWrite = true);
		// Absolute debugger access bypasses DSR, unmapped warnings and CPU hooks.
		MMURegion* DebugRegion(size_t offset) const {
			if (offset >= 0x1000000) return nullptr;
			auto* page = segment_dispatch[offset >> 16];
			return page ? page[offset & 0xffff].region : nullptr;
		}
		size_t getRealOffset(size_t offset);


		std::vector<MMURegion*> GetRegions();
		void RegisterRegion(MMURegion *region);
		void UnregisterRegion(MMURegion *region);
	};
}

