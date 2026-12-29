#pragma once
#include "API/DebugMemory.hpp"
#include "Core/VariableFormat.hpp"
#include <optional>
#include <map>

namespace casioemu {

inline bool HasDebugVariables(HardwareId hw) {
	return hw==HW_CLASSWIZ || hw==HW_CLASSWIZ_II || hw==HW_ES_PLUS;
}

struct DebugVariablePart { uint32_t address; std::string value, hex; };
struct DebugVariableRow { const char* name; DebugVariablePart real; std::optional<DebugVariablePart> imaginary; };
struct DebugVariableTable { bool complex = false; std::vector<DebugVariableRow> rows; };

// A NativeSession has fixed hardware and a finite set of variable addresses.
// Reuse the formatted value only when every raw byte at that address matches.
using DebugVariableCache=std::map<uint32_t,std::pair<std::string,DebugVariablePart>>;

inline DebugVariableTable ReadDebugVariables(Emulator& emu,DebugVariableCache* cache=nullptr) {
	const auto hw=emu.hardware_id;
	if (!HasDebugVariables(hw)) return {};
	const std::lock_guard lock(emu.access_mx);
	DebugVariableTable table;
	table.complex=PeekDebugByte(emu.chipset,GetModeOffset(hw))==0xc4;
	auto part=[&](uint32_t address) {
		std::string raw(GetVariableSize(hw),0);
		for (size_t i=0;i<raw.size();++i) raw[i]=char(PeekDebugByte(emu.chipset,address+i));
		if(cache) {
			const auto old=cache->find(address);
			if(old!=cache->end()&&old->second.first==raw)return old->second.second;
		}
		DebugVariablePart formatted{address,BCD2Str(raw.data(),hw),ConvHex(raw.data(),raw.size())};
		if(cache)cache->insert_or_assign(address,std::make_pair(std::move(raw),formatted));
		return formatted;
	};
	for (const auto& v:GetVariableOffsets(hw)) {
		if (table.complex && std::string_view(v.Name)=="PreAns") continue;
		table.rows.push_back({v.Name,part(v.RealPartOffset),part(v.RealPartOffset+GetReImOffset(hw))});
	}
	if (hw==HW_CLASSWIZ_II) table.rows.push_back({"Theta",part(0xbdec),{}});
	return table;
}

} // namespace casioemu
