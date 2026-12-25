#pragma once
#include <vector>
#include <cmath>
using word = unsigned short;
using byte = unsigned char;
struct RomInfo {
	char ver[9];
	byte cid[8];
	word desired_sum;
	word real_sum;
	enum {
		Unknown,
		ES,
		ESP,
		ESP2nd,
		CWX,
		CWII,
		Fx5800p,
	} type;
	bool ok;
};
// CalcID is an eight-byte field in the ROM header. Match the existing
// little-endian display on every architecture without aliased pointer reads.
inline unsigned long long rom_calc_id(const RomInfo& info) noexcept {
	unsigned long long id=0;
	for (unsigned i=0;i<sizeof(info.cid);++i)
		id|=static_cast<unsigned long long>(info.cid[i])<<(8*i);
	return id;
}
inline char get_pd(byte pd) {
	if (pd == 0)
		return '-';
	auto lg = log(pd) / log(2);
	if (int(lg) != lg) {
		return '?';
	}
	return int(lg) + '0';
}

RomInfo rom_info(std::vector<byte>& rom, const std::vector<byte>& flash, bool checksum = true);