// Standalone mapping/constraint boundary regression (no ROM or display).
// c++ -std=c++20 -I CasioEmuMsvc/src CasioEmuMsvc/tests/debug_rules.cpp -o debug-rules
#include "API/DebugConstraints.hpp"
#include "Chipset/CodeAddressMap.hpp"
#include <cassert>
#include <iostream>

using namespace casioemu;
int main() {
	auto location=[](HardwareId hw,size_t at,size_t rom,size_t flash=0,
			bool access=false,bool remap=false,size_t width=1) {
		return ResolveNxCodeImage(hw,at,rom,flash,access,remap,width);
	};
	auto expect=[](CodeImageLocation actual,CodeStorage storage,size_t at=0) {
		assert(actual.storage==storage);
		if(actual.backed())assert(actual.offset==at);
	};
	for(auto hw:{HW_ES_PLUS,HW_SOLARII}) {
		expect(location(hw,0x1ffff,0x20000),CodeStorage::Rom,0x1ffff);
		expect(location(hw,0x20000,0x20000),CodeStorage::Zero);
		expect(location(hw,0x1ffff,0x20000,0,false,false,2),CodeStorage::Zero);
	}
	for(auto hw:{HW_CLASSWIZ,HW_TI_MATH_PRINT}) {
		expect(location(hw,0xfe00,0x60000),CodeStorage::Ones);
		expect(location(hw,0x3ffff,0x60000),CodeStorage::Rom,0x3ffff);
		expect(location(hw,0x50000,0x60000),CodeStorage::Zero);
		expect(location(hw,0x50000,0x60000,0,true,false),CodeStorage::Rom,0x50000);
		expect(location(hw,0x0000,0x60000,0,false,true),CodeStorage::Rom,0xfe00);
		expect(location(hw,0x0200,0x60000,0,false,true),CodeStorage::Rom,0x0200);
		expect(location(hw,0x50000,0x60000,0,true,true),CodeStorage::Rom,0x5fe00);
	}
	for(auto rom:{size_t(0x60000),size_t(0x80000)}) {
		expect(location(HW_CLASSWIZ_II,0x5dfff,rom),CodeStorage::Rom,0x5dfff);
		expect(location(HW_CLASSWIZ_II,0x5e000,rom),CodeStorage::Ones);
		expect(location(HW_CLASSWIZ_II,0x60000,rom),rom==0x80000?CodeStorage::Rom:CodeStorage::Ones,0x60000);
		expect(location(HW_CLASSWIZ_II,0x70000,rom),CodeStorage::Rom,0x5e000);
		expect(location(HW_CLASSWIZ_II,0x71fff,rom),CodeStorage::Rom,0x5ffff);
		expect(location(HW_CLASSWIZ_II,0x72000,rom),CodeStorage::Ones);
		expect(location(HW_CLASSWIZ_II,0xf0000,rom),CodeStorage::Rom,0x5e000);
		auto ranges=NxCodeImageRanges(HW_CLASSWIZ_II,rom,0,true);
		size_t index=0;
		for(size_t pc=0;pc<kNxCodeAddressBytes;++pc) {
			while(index<ranges.size()&&pc>=ranges[index].codeByte+ranges[index].byteLength)++index;
			auto actual=location(HW_CLASSWIZ_II,pc,rom);
			const bool found=index<ranges.size()&&pc>=ranges[index].codeByte;
			assert(found==actual.backed());
			if(found)expect(actual,ranges[index].storage,ranges[index].memoryByte+pc-ranges[index].codeByte);
		}
	}
	expect(location(HW_FX_5800P,0x1ffff,0x20000,0x80000),CodeStorage::Rom,0x1ffff);
	expect(location(HW_FX_5800P,0x20000,0x20000,0x80000),CodeStorage::Ones);
	expect(location(HW_FX_5800P,0x80000,0x20000,0x80000),CodeStorage::Flash,0);
	expect(location(HW_FX_5800P,0xfffff,0x20000,0x80000),CodeStorage::Flash,0x7ffff);
	using namespace debug_constraints;
	assert(clockHz.max==(uint32_t{1}<<clockExponent.max));
	assert(irq.contains(5)&&irq.contains(63)&&!irq.contains(4)&&!irq.contains(64));
	assert(brightness.contains(1)&&brightness.contains(8)&&!brightness.contains(0.99));
	assert(traceRequestCapacity.min==1&&traceRequestCapacity.max==traceMaxCapacity);
	std::cout<<"PASS nX code backing, mirrors, image bounds, CWX live overlays, debugger ranges and constraints\n";
}
