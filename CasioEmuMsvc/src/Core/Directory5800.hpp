#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace casioemu {

struct Fx5800FileEntry {
	std::string name; // calculator encoding; presentation decides how to render
	uint32_t address, count;
	bool folder, valid;
};

struct Fx5800Directory {
	uint32_t address;
	std::vector<Fx5800FileEntry> entries;
};

template<class Peek>
std::optional<Fx5800Directory> ReadFx5800Directory(uint32_t address, uint32_t count, Peek peek) {
	constexpr uint32_t start = 0x40000, end = 0x48000;
	const bool root = address == 0;
	const uint32_t stride = root ? 20 : 24;
	if (root) { address = 0x40060; count = 10; }
	if (address < start || address >= end || count > (end - address) / stride) return {};
	Fx5800Directory result{address,{}};
	auto word = [&](uint32_t offset) {
		uint32_t value = 0;
		for (unsigned i = 0; i < 4; ++i) value |= uint32_t(peek(offset+i)) << (8*i);
		return value;
	};
	for (uint32_t i = 0; i < count; ++i) {
		const auto offset = address + stride * i;
		std::string name;
		for (uint32_t j = 0; j < 11; ++j) {
			const auto c = peek(offset+j);
			if (!c) break;
			name.push_back(static_cast<char>(c));
		}
		if (name.empty()) continue;
		const auto ptr = word(offset + 12), length = word(offset + 16);
		const bool folder = ptr > start;
		const auto target = folder ? uint64_t(ptr) : uint64_t(address) + ptr;
		const bool valid = target >= start && target < end && (!folder || length <= (end - target) / 24);
		result.entries.push_back({std::move(name),static_cast<uint32_t>(target),length,folder,valid});
	}
	return result;
}

} // namespace casioemu
