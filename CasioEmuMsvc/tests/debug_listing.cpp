// Exercise the production Disassembly builder with synthetic backing images,
// including a 512 KiB CWII image that normal native startup trims to 384 KiB.
// Link against CasioEmuNativeCore from the normal native build.
#include "API/Disassembly.hpp"
#include <cassert>
#include <iostream>

using namespace casioemu;
int main() {
	auto word=[](const Disassembly& listing,uint32_t pc) {
		auto index=listing.index(pc);
		assert(index<listing.lines.size()&&listing.lines[index].pc==pc);
		return listing.lines[index].bytes;
	};
	for(auto size:{size_t(0x60000),size_t(0x80000)}) {
		Disassembly::Source image{Disassembly::Architecture::Nx,std::vector<uint8_t>(size),{},{},HW_CLASSWIZ_II};
		image.rom[0x5e000]=1;
		if(size==0x80000){image.rom[0x60000]=3;image.rom[0x70000]=7;}
		Disassembly listing(image);
		assert(word(listing,0x70000)=="0001");
		assert(word(listing,0x5e000)=="FFFF");
		assert(word(listing,0x60000)==(size==0x80000?"0003":"FFFF"));
	}
	Disassembly::Source fx{Disassembly::Architecture::Nx,std::vector<uint8_t>(0x20000),
		std::vector<uint8_t>(0x80000),{},HW_FX_5800P};
	fx.flash[0]=5;
	Disassembly listing(fx);
	assert(word(listing,0x80000)=="0005");
	assert(word(listing,0x20000)=="FFFF");
	std::cout<<"PASS actual disassembly builder: 384/512 KiB CWII synthetic backing and nX flash\n";
}
