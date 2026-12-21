// g++ -std=c++20 CasioEmuMsvc/tests/disassembly_presentation.cpp -o /tmp/disassembly-presentation
#include "../src/API/DisassemblyPresentation.hpp"
#include <cassert>
#include <iostream>

int main() {
	using casioemu::DisassemblyArchitecture;
	using casioemu::PresentInstruction;
	const auto nx=DisassemblyArchitecture::Nx, eps=DisassemblyArchitecture::Eps, ti=DisassemblyArchitecture::T4x;
	const std::string branch="BNE     $00444";
	assert(PresentInstruction(nx,branch,0x444,".l_44")=="BNE     .l_44");
	assert(branch=="BNE     $00444");
	assert(PresentInstruction(nx,"BL      $09288",0x9288,"f_9288")=="BL      f_9288");
	assert(PresentInstruction(nx,branch,0x444,"")=="BNE     00444");
	assert(PresentInstruction(nx,branch+" ; price $3",0x444,".l_44")=="BNE     .l_44 ; price $3");
	assert(PresentInstruction(nx,"MOV     $1234",-1,"label")=="MOV     $1234");
	assert(PresentInstruction(nx,branch,0x44,"wrong") == branch);
	assert(PresentInstruction(eps,"JGE\tA, #0x20, 0x8000 ; test",0x18000,"flash_entry")=="JGE\tA, #0x20, flash_entry ; test");
	assert(PresentInstruction(eps,"MOV\tA, #0x20",-1,"name")=="MOV\tA, #0x20");
	assert(PresentInstruction(eps,"LJMP\t0x18000",0x18000,"")=="LJMP\t0x18000");
	assert(PresentInstruction(ti,"CALL 0412",0x412,"unused")=="CALL 0412");
	assert(PresentInstruction(ti,"JP page:000 ; runtime page latch",-1,"unused")=="JP page:000 ; runtime page latch");
	std::cout<<"PASS shared presentation (nX, ePS, T4x), raw text and non-target dollar signs preserved\n";
}
