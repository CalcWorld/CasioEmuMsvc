#pragma once
#include "Chipset/ePSCpu.h"

template<class ReadCodeWord>
inline bool Eps6800BranchTargetFrom(ReadCodeWord read, uint32_t pc, uint16_t opcode, uint32_t& target) {
	const uint16_t group = opcode & 0xff00u;
	if ((opcode & 0xfff0u) == 0x0020u || (opcode & 0xfff0u) == 0x0030u) {
		target = (static_cast<uint32_t>(opcode & 0x000fu) << 16) | read(pc + 1);
		return true;
	}
	if ((opcode & 0xf000u) == 0x3000u) {
		target = opcode & 0x0fffu;
		return true;
	}
	if ((opcode & 0xe000u) == 0xc000u || (opcode & 0xe000u) == 0xe000u) {
		target = ((pc + 1) & ~0x1fffu) | (opcode & 0x1fffu);
		return true;
	}
	if ((opcode & 0xf800u) == 0x5000u || (opcode & 0xf800u) == 0x5800u) {
		target = ((pc + 1) & ~0xffffu) | read(pc + 1);
		return true;
	}
	switch (group) {
	case 0x4700u: case 0x4800u: case 0x4900u:
	case 0x5500u: case 0x5600u: case 0x5700u:
	case 0x6000u:
		target = ((pc + 1) & ~0xffffu) | read(pc + 1);
		return true;
	default:
		return false;
	}
}

inline bool Eps6800BranchTarget(const casioemu::ePSCPU& cpu,uint32_t pc,uint16_t opcode,uint32_t& target) {
	return Eps6800BranchTargetFrom([&](uint32_t address){return cpu.ReadCodeWord(address);},pc,opcode,target);
}
