#pragma once
#include <cstdint>

namespace casioemu::debug_constraints {

// Shared numeric contract for the debugger, native UI and built-in MCP.
template<class T> struct Range {
	T min,max;
	template<class Value> constexpr bool contains(Value value) const {
		return value>=min && value<=max;
	}
};
inline constexpr Range<uint32_t> clockExponent{1,28};
inline constexpr Range<uint32_t> clockHz{1,uint32_t{1}<<clockExponent.max};
inline constexpr Range<int> threshold{0,63}, buffer{0,2}, pd{0,255}, irq{5,63};
inline constexpr Range<float> brightness{1.0f,8.0f};
inline constexpr int brightnessScale=100; // "configure brightness" is in hundredths.
inline constexpr uint32_t bitmapAddressMask=0xfffff;
inline constexpr uint32_t bitmapMaxBytes=131073;
inline constexpr uint32_t traceMaxCapacity=65536;
inline constexpr Range<uint32_t> traceRequestCapacity{1,traceMaxCapacity};

} // namespace casioemu::debug_constraints
