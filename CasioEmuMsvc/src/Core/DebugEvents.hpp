#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace casioemu { class CPU; class MMU; class Chipset; }

struct FunctionEventArgs {
	uint32_t pc{};
	uint32_t lr{};
};
struct MemoryEventArgs {
	uint32_t offset{};
	bool handled{};
	uint8_t value{};
};
struct InterruptEventArgs {
	uint8_t index{};
	bool handled{};
};
struct InstructionEventArgs {
	uint32_t pc_before;
	uint32_t pc_after;
	bool should_break{};
	uint8_t stack_pointer{};
};
struct StandaloneFunctionEventArgs {
	FunctionEventArgs function{};
	uint32_t accumulator{};
	std::string backtrace;
};

using EpsFunctionEventArgs = StandaloneFunctionEventArgs;
