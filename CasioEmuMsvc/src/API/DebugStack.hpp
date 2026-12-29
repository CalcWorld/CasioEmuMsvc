#pragma once
#include "Chipset/Chipset.hpp"
#include "Chipset/CPU.hpp"
#include "Chipset/ePSCpu.h"
#include "Chipset/T4xCore.hpp"
#include "API/DebuggerTypes.h"
#include <optional>
#include <algorithm>

namespace casioemu {
	inline std::optional<uint32_t> DebugReturnAddress(CPU& cpu) {
		auto stk=cpu.stack.get();
		if (stk->empty() || stk->back().is_jump) return {};
		return stk->back().lr_pushed ? stk->back().lr
			: (uint32_t(cpu.reg_lcsr.raw)<<16) | cpu.reg_lr.raw;
	}
	template<class Lookup>
	std::vector<DebugStackFrameInfo> DebugStack(Chipset& chip, Lookup symbol,const Eps6800DebugSnapshot* cached=nullptr) {
		std::vector<DebugStackFrameInfo> result;
		if (auto* core = chip.t4x) {
			const auto frames = core->StackFrames();
			for (auto it = frames.rbegin(); it != frames.rend(); ++it)
				result.push_back({it->pc, it->lr, it->sp, 0, 0, true, it->interrupt, symbol(it->pc)});
			return result;
		}
		if (auto* eps = chip.epscpu) {
			const auto snapshot = cached?*cached:eps->DebugSnapshot();
			/* Innermost frame first, matching the legacy stack walk. */
			for (size_t i = std::min<size_t>(snapshot.stack_pointer,snapshot.stack.size()); i-- > 0;) {
				const uint32_t pc = snapshot.stack[i];
				result.push_back({pc, 0, static_cast<uint32_t>(i), 0, 0, false, false, symbol(pc)});
			}
			return result;
		}
		auto stack = chip.cpu.stack.get();
		result.reserve(stack->size());
		for (auto it = stack->rbegin(); it != stack->rend(); ++it) {
			result.push_back({
				it->new_pc,
				it->lr,
				it->sp,
				it->er0,
				it->er2,
				it->lr_pushed,
				it->is_jump,
				symbol(it->new_pc),
			});
		}
		return result;
	}
}
