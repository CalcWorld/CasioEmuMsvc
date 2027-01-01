#pragma once
#include "ModelInfo.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace casioemu {

// nX PCs are byte addresses. The backing ROM/Flash image offsets are not
// necessarily the same address. Keep the instruction fetch and debugger's
// canonical program image on the same mapping, independently of the UI.
enum class CodeStorage { Rom, Flash, Zero, Ones };
struct CodeImageLocation {
	CodeStorage storage;
	size_t offset=0;
	constexpr bool backed() const {return storage==CodeStorage::Rom || storage==CodeStorage::Flash;}
};

inline constexpr size_t kNxCodeAddressBytes=0x100000;
inline constexpr size_t kNxCodeBankBytes=kNxCodeAddressBytes/2;
inline constexpr size_t NxCanonicalCodeBytes(size_t flashSize) {
	return flashSize?kNxCodeAddressBytes:kNxCodeBankBytes;
}

// Width is one for a debugger byte, two for an instruction fetch. The
// latter must not read beyond the backing image (including truncated ROMs).
// SegmentAccess/remap are the existing live CWX/MathPrint fetch overlays.
inline constexpr CodeImageLocation ResolveNxCodeImage(HardwareId hardware,size_t address,
		size_t romSize,size_t flashSize,bool segmentAccess=false,bool remap=false,size_t width=1) {
	auto bounded=[width](CodeStorage storage,size_t offset,size_t size,CodeStorage missing) {
		return offset<size && width<=size-offset ? CodeImageLocation{storage,offset} : CodeImageLocation{missing};
	};
	auto rom=[&](size_t offset,CodeStorage missing=CodeStorage::Ones) {
		return bounded(CodeStorage::Rom,offset,romSize,missing);
	};
	size_t segment=address>>16;
	const size_t within=address&0xffff;
	switch(hardware) {
	case HW_ES_PLUS:
	case HW_SOLARII:
		return rom(address,CodeStorage::Zero);
	case HW_TI_MATH_PRINT:
	case HW_CLASSWIZ:
		if(segmentAccess && segment==5)segment=0;
		if(segment>=4)return {CodeStorage::Zero};
		if(remap)return rom(address+(segment==0 && within<0x200?0xfe00:0));
		if(segment==0 && within>=0xfe00)return {CodeStorage::Ones};
		return rom(address);
	case HW_CLASSWIZ_II:
		address&=kNxCodeBankBytes-1;
		segment&=7;
		if(segment==7) {
			if(within>=0x2000)return {CodeStorage::Ones};
			address=0x5e000+within;
		} else if(segment==5 && within>=0xe000)return {CodeStorage::Ones};
		return rom(address);
	case HW_FX_5800P:
		if(segment<2)return rom(address);
		if(segment>=8)return bounded(CodeStorage::Flash,address&(kNxCodeBankBytes-1),flashSize,CodeStorage::Ones);
		return {CodeStorage::Ones};
	case HW_EPS6800:
	case HW_EPS6009:
	case HW_EPS9500:
	case HW_EPS6800_W192:
		return {CodeStorage::Ones}; // Native ePS reads its own code words.
	default:
		return {CodeStorage::Zero};
	}
}

struct CodeImageRange {
	CodeStorage storage;
	size_t codeByte,memoryByte,byteLength;
	unsigned addressBytes=1;
};

// This is a compact, canonical map of the program image, as used by the
// disassembly listing. Live CWX remap overlays are not separate ROM images.
// The CWII mirrored top address bit is useful when locating an actual PC,
// but the reverse mapping uses its first (canonical) range.
inline std::vector<CodeImageRange> NxCodeImageRanges(HardwareId hardware,size_t romSize,
		size_t flashSize,bool includeMirrors=false) {
	std::vector<CodeImageRange> ranges;
	const auto limit=includeMirrors && hardware==HW_CLASSWIZ_II?kNxCodeAddressBytes:NxCanonicalCodeBytes(flashSize);
	for(size_t address=0;address<limit;++address) {
		const auto destination=ResolveNxCodeImage(hardware,address,romSize,flashSize);
		if(!destination.backed())continue;
		if(!ranges.empty()) {
			auto& last=ranges.back();
			if(last.storage==destination.storage && last.codeByte+last.byteLength==address &&
					last.memoryByte+last.byteLength==destination.offset) {
				++last.byteLength;
				continue;
			}
		}
		ranges.push_back({destination.storage,address,destination.offset,1});
	}
	return ranges;
}

} // namespace casioemu
