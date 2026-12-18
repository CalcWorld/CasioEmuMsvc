// Standalone check:
// clang++ -std=c++20 -I CasioEmuMsvc/src CasioEmuMsvc/tests/model_editor_revision.cpp -o /tmp/model-editor-revision
#include "Models/LocalModelEditor.hpp"
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>

template<class Rep>
std::string text(Rep ticks) {
	std::ostringstream out;
	casioemu::local_editor::WriteRevisionTicks(out, ticks);
	return out.str();
}

int main() {
	assert(text(0) == "0");
	assert(text(int64_t(-1000000001)) == "-1000000001");
	assert(text((std::numeric_limits<int64_t>::min)()) == "-9223372036854775808");
	assert(text((std::numeric_limits<uint64_t>::max)()) == "18446744073709551615");
#ifdef __SIZEOF_INT128__
	using Signed = __int128;
	using Unsigned = unsigned __int128;
	using FileDuration = std::chrono::duration<Signed, std::nano>;
	constexpr auto high = static_cast<Signed>(1) << 126;
	constexpr auto low = -high - high;
	assert(text(FileDuration(low).count()) == "-170141183460469231731687303715884105728");
	assert(text(FileDuration(low + 1).count()) == "-170141183460469231731687303715884105727");
	assert(text(FileDuration(high).count()) == "85070591730234615865843651857942052864");
	assert(text(~Unsigned{0}) == "340282366920938463463374607431768211455");
	std::cout << "PASS original tick precision including signed and unsigned 128-bit extrema\n";
#else
	std::cout << "PASS signed and unsigned 64-bit ticks (no 128-bit compiler type)\n";
#endif
}
