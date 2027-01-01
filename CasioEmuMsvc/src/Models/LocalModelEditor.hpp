#pragma once

#include "KeyboardLayout.hpp"
#include "ModelConfig.h"
#include "ModelExtraKeys.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <algorithm>
#include <climits>
#include <limits>
#include <map>
#include <sstream>
#include <set>
#include <stdexcept>

namespace casioemu::local_editor {
	using Json = nlohmann::json;
	namespace fs = std::filesystem;

	struct Invalid : std::runtime_error {
		std::string field;
		Invalid(const char* message, std::string field = {}) : std::runtime_error(message), field(std::move(field)) {}
	};

	inline Json RectJson(const Rect& r) { return {r.x, r.y, r.w, r.h}; }
	inline bool Equal(const Rect& a, const Rect& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

	// file_time_type::duration::rep can be wider than the stream's integer
	// overloads (e.g. signed 128-bit on Darwin). Do not narrow the ticks or
	// negate the whole value: the minimum signed value has no positive peer.
	template<class Rep>
	inline void WriteRevisionTicks(std::ostream& stream, Rep ticks) {
		char digits[sizeof(Rep) * CHAR_BIT + 1];
		auto* end = digits + sizeof(digits);
		auto* first = end;
		const bool negative = ticks < 0;
		do {
			const auto digit = static_cast<int>(ticks % 10);
			*--first = static_cast<char>('0' + (digit < 0 ? -digit : digit));
			ticks /= 10;
		} while (ticks != 0);
		if (negative) *--first = '-';
		stream.write(first, end - first);
	}

	inline std::string Revision(const fs::path& folder, const ModelInfo& model) {
		std::ostringstream data;
		model.Write(data);
		for (const auto& file : {folder / MODEL_CONFIG_JSON, folder / MODEL_CONFIG_BIN, folder / model.board_path}) {
			std::error_code error;
			if (!fs::is_regular_file(file,error)) continue;
			const auto stamp = fs::last_write_time(file,error);
			if (error) continue;
			const auto size = fs::file_size(file,error);
			if (error) continue;
			data.put('\n');
			WriteRevisionTicks(data, stamp.time_since_epoch().count());
			data << '\n' << size;
		}
		uint64_t key = 14695981039346656037ull;
		for (unsigned char c : data.str()) key = (key ^ c) * 1099511628211ull;
		return std::to_string(key);
	}

	inline bool HasBoardSource(const fs::path& folder, const ModelInfo& model) {
		return !model.board_path.empty() && fs::is_regular_file(folder / model.board_path);
	}

	inline Json Snapshot(const fs::path& folder, const ModelInfo& m) {
		Json keys = Json::array(), sprites = Json::array(), status = Json::array(), hardware = Json::array();
		std::string defs;
		for (const auto& b : m.buttons) {
			keys.push_back({{"keyname",b.keyname},{"kiko",b.kiko},{"rect",RectJson(b.rect)},{"shape",b.svg_shape}});
			if (defs.empty()) defs = b.svg_defs;
		}
		for (const auto& [name, s] : m.sprites)
			sprites.push_back({{"name",name},{"source",RectJson(s.src)},{"dest",RectJson(s.dest)},{"shape",s.svg_shape}});
		for (const auto& [name, index] : m.status_sprite_indexes) {
			const auto it = std::find_if(m.status_indicators.begin(),m.status_indicators.end(),
				[&](const auto& match){return match.sprite_name == name;});
			Json item{{"name",name},{"index",index}};
			if (it != m.status_indicators.end()) {
				item["byte"] = it->byte_offset;
				item["bit"] = it->bit;
			}
			status.push_back(std::move(item));
		}
		for (const auto& spec : HARDWARE_DESCRIPTORS)
			hardware.push_back({spec.hardware_id,spec.display_name});
		const auto displayFolder = folder.filename().u8string();
		return {
			{"revision",Revision(folder,m)},{"folder",std::string(displayFolder.begin(),displayFolder.end())},
			{"board",!m.board_path.empty()},{"boardSource",HasBoardSource(folder,m)},{"boardPath",m.board_path},
			{"hasJson",fs::is_regular_file(folder / MODEL_CONFIG_JSON)},
			{"extra",std::vector<std::pair<std::string,std::string>>(m.extra.begin(),m.extra.end())},
			{"knownExtraKeys",model_extra::Known},
			{"panelSvg",IsSvgInterface(m.interface_path)},
			{"hardwareOptions",std::move(hardware)},{"keys",std::move(keys)},{"sprites",std::move(sprites)},
			{"status",std::move(status)},{"defs",std::move(defs)},
			{"general",{
				{"name",m.model_name},{"hardware",m.hardware_id},{"interfacePath",m.interface_path},{"romPath",m.rom_path},
				{"flashPath",m.flash_path},{"csrMask",m.csr_mask},{"pdValue",m.pd_value},{"real",m.real_hardware},
				{"sampleRom",m.is_sample_rom},{"newScreen",m.enable_new_screen},{"legacyKo",m.legacy_ko},
				{"ink",{m.ink_color.r,m.ink_color.g,m.ink_color.b}}
			}}
		};
	}

	inline int Int(const Json& value, const char* field, int min=(std::numeric_limits<int>::min)(), int max=(std::numeric_limits<int>::max)()) {
		if (!value.is_number_integer()) throw Invalid("integer",field);
		if (value.is_number_unsigned() && value.get<uint64_t>() > static_cast<uint64_t>((std::numeric_limits<int>::max)()))
			throw Invalid("range",field);
		const auto n=value.get<int64_t>();
		if (n < min || n > max) throw Invalid("range",field);
		return static_cast<int>(n);
	}

	inline Rect ReadRect(const Json& value, const char* field) {
		if (!value.is_array() || value.size()!=4) throw Invalid("rectangle",field);
		return {Int(value[0],field),Int(value[1],field),Int(value[2],field),Int(value[3],field)};
	}

	inline void CheckRect(const Rect& r, const char* field) {
		if (r.w <= 0 || r.h <= 0 || static_cast<int64_t>(r.x) + r.w > (std::numeric_limits<int>::max)()
			|| static_cast<int64_t>(r.y) + r.h > (std::numeric_limits<int>::max)())
			throw Invalid("rectangle",field);
	}

	inline ModelInfo Apply(const fs::path& folder, const ModelInfo& before, const Json& change) {
		ModelInfo m = before;
		const bool board = !m.board_path.empty();
		const auto& g = change.at("general");
		m.model_name = g.at("name").get<std::string>();
		const int hw = Int(g.at("hardware"),"hardware",HW_MIN,HW_MAX);
		if (!FindHardwareDescriptor(static_cast<unsigned short>(hw))) throw Invalid("range","hardware");
		m.hardware_id = static_cast<unsigned short>(hw);
		auto file = [&](const char* field,const std::string& old,bool optional) {
			auto value=g.at(field).get<std::string>();
			if (value == old || (value.empty() && optional)) return value;
			// Match the native model loader: an absolute path selects that file;
			// relative names (including shared paths) resolve from the model folder.
			std::error_code error;
			if (value.empty() || value.find('\0') != std::string::npos || !fs::is_regular_file(folder/value,error))
				throw Invalid("asset",field);
			return value;
		};
		if (board && g.contains("boardPath")) m.board_path=file("boardPath",before.board_path,false);
		if (change.contains("extra")) {
			const auto& entries=change.at("extra");
			if (!entries.is_array()) throw Invalid("extra","extra");
			m.extra.clear();
			for (const auto& pair:entries) {
				if (!pair.is_array() || pair.size()!=2) throw Invalid("extra","extra");
				auto key=pair.at(0).get<std::string>();
				if (key.find_first_not_of(" \t\r\n")==std::string::npos ||
					!m.extra.emplace(key,pair.at(1).get<std::string>()).second)
					throw Invalid("extra","extra");
			}
		}
		m.interface_path=file("interfacePath",before.interface_path,false);
		m.rom_path=file("romPath",before.rom_path,false);
		m.flash_path=file("flashPath",before.flash_path,true);
		// These are the existing ImGui editor fields. Retain legacy values
		// outside the slider's range until that specific field is changed.
		const int csr = Int(g.at("csrMask"),"csrMask",0,65535);
		if (csr != before.csr_mask && csr > 15) throw Invalid("range","csrMask");
		m.csr_mask = static_cast<unsigned short>(csr);
		const int pd = Int(g.at("pdValue"),"pdValue",0,255);
		if (pd != before.pd_value && pd > 15) throw Invalid("range","pdValue");
		m.pd_value = static_cast<unsigned char>(pd);
		m.real_hardware=g.at("real").get<bool>();
		m.is_sample_rom=g.at("sampleRom").get<bool>();
		m.enable_new_screen=g.at("newScreen").get<bool>();
		m.legacy_ko=g.at("legacyKo").get<bool>();
		const auto& ink=g.at("ink");
		m.ink_color={Int(ink.at(0),"ink",0,255),Int(ink.at(1),"ink",0,255),Int(ink.at(2),"ink",0,255)};

		const auto& keys = change.at("keys");
		if (!keys.is_array() || keys.size()!=m.buttons.size()) throw Invalid("keys","keys");
		bool changed_matrix = m.hardware_id != before.hardware_id;
		for (size_t i=0; i<m.buttons.size(); ++i) {
			auto& b=m.buttons[i];
			const auto& item=keys.at(i);
			b.keyname=item.at("keyname").get<std::string>();
			const int code=Int(item.at("kiko"),"kiko");
			const auto rect=ReadRect(item.at("rect"),"keyRect");
			if (board && (code!=b.kiko || !Equal(rect,b.rect))) throw Invalid("board-readonly","keys");
			if (code != b.kiko) changed_matrix=true;
			if (!Equal(rect,b.rect)) CheckRect(rect,"keyRect");
			b.kiko=code;
			b.rect=rect;
		}
		if (changed_matrix) {
			std::set<int> slots;
			for (const auto& b:m.buttons) {
				if (b.kiko < 0 || b.kiko > 255) throw Invalid("range","kiko");
				const int slot=ButtonSlotForCode(static_cast<uint8_t>(b.kiko),m.hardware_id);
				if (slot < 0 || slot >= BUTTON_SLOT_COUNT) throw Invalid("range","kiko");
				if (!slots.insert(slot).second) throw Invalid("kiko-conflict","kiko");
			}
		}

		const auto& sprites = change.at("sprites");
		if (!sprites.is_array() || sprites.size()!=m.sprites.size()) throw Invalid("sprites","sprites");
		std::set<std::string> seen;
		for (const auto& item:sprites) {
			auto name=item.at("name").get<std::string>();
			auto it=m.sprites.find(name);
			if (it==m.sprites.end() || !seen.insert(name).second) throw Invalid("sprites","sprites");
			auto& sprite=it->second;
			const auto src=ReadRect(item.at("source"),"spriteSource"), dest=ReadRect(item.at("dest"),"spriteDest");
			const bool source_moved=!Equal(src,sprite.src), dest_moved=!Equal(dest,sprite.dest);
			if (board && (source_moved || dest_moved)) throw Invalid("board-readonly","sprites");
			if (source_moved) {
				CheckRect(src,"spriteSource");
				if (src.x<0 || src.y<0) throw Invalid("rectangle","spriteSource");
			}
			if (dest_moved) CheckRect(dest,"spriteDest");
			sprite.src=src;
			sprite.dest=dest;
		}

		const auto& statuses = change.at("status");
		if (!statuses.is_array() || statuses.size()!=m.status_sprite_indexes.size()) throw Invalid("status","status");
		seen.clear();
		for (const auto& item:statuses) {
			auto name=item.at("name").get<std::string>();
			auto it=m.status_sprite_indexes.find(name);
			if (it==m.status_sprite_indexes.end() || !seen.insert(name).second) throw Invalid("status","status");
			const int index=Int(item.at("index"),"statusIndex",0);
			if (index!=it->second && !HasBoardSource(folder,m)) throw Invalid("missing-board","statusIndex");
			it->second=index;
		}
		return m;
	}
}
