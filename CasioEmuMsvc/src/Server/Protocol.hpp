#pragma once
#include "../../third_party/nlohmann/json.hpp"
#include "ModelInfo.h"
#include <algorithm>
#include <set>

namespace casioemu::server {
using Json = nlohmann::json;
using Bytes = std::vector<uint8_t>;

namespace wire {
inline constexpr unsigned version = 1;
inline constexpr unsigned slots = 32, maxHz = 60, maxPending = 32;
inline constexpr size_t commandBytes = 128, maxPacketBytes = 256*1024+commandBytes;
inline constexpr size_t snapshotLabelBytes = 1024;
inline constexpr char model[] = "model";
inline constexpr char frame[] = "frame";
inline constexpr char debug[] = "debug";
inline constexpr char update[] = "update";
inline constexpr char key[] = "key";
inline constexpr char pause[] = "pause";
inline constexpr char reset[] = "reset";
inline constexpr char release[] = "release";
inline constexpr char subscribe[] = "subscribe";
inline constexpr char unsubscribe[] = "unsubscribe";
inline constexpr char detach[] = "detach";
inline constexpr char stop[] = "stop";
inline constexpr char lcdSettings[] = "lcd-settings"; // Private worker command.
#ifdef __ANDROID__
inline constexpr char mobileForeground[]="mobile-foreground"; // Internal Activity lifecycle, not a client command.
#endif

// Private worker link: normal messages start with a MessagePack array header.
// Prefix directed replies with a channel, stripped before browser delivery.
constexpr char directed = 'D', stream = 'S', pluginStatus = 'P';

inline Json rect(Rect r) { return {r.x, r.y, r.w, r.h}; }

template<class StatusName>
inline Json describe(const ModelInfo& model, int width, int height, int statusCount, StatusName statusName, bool buzzer) {
	const auto& face = model.sprites.at("rsd_interface");
	// Segmented Solar II models can consist entirely of status sprites.
	const SpriteInfo empty{};
	const auto& pixel = model.sprites.count("rsd_pixel") ? model.sprites.at("rsd_pixel") : empty;
	Json keys = Json::array(), icons = Json::array();
	std::string defs;
	for (const auto& button : model.buttons) {
		keys.push_back({button.kiko, button.keyname, rect(button.rect), button.svg_shape});
		if (defs.empty()) defs = button.svg_defs;
	}
	for (int i = 0; i < statusCount; ++i) {
		const char* name = statusName(i);
		if (!name || !model.sprites.count(name)) { icons.push_back(nullptr); continue; }
		const auto& sprite = model.sprites.at(name);
		icons.push_back({rect(sprite.src), rect(sprite.dest), sprite.svg_shape, name});
	}
	const auto& ink = model.ink_color;
	return {wire::model, version, model.model_name, rect(face.src), rect(face.dest), keys,
		width, height, rect(pixel.src), rect(pixel.dest), icons,
		!model.board_path.empty(), defs, {ink.r,ink.g,ink.b},
		{{"subscriptions",true},{"buzzer",buzzer},{"panelSvg",IsSvgInterface(model.interface_path)}}};
}

inline Json displayFrame(uint64_t seq, bool paused, const Bytes& pixels, const Bytes& icons,
		const std::set<int>& held, uint64_t resetId, uint64_t revision) {
	return {frame,seq,paused,Json::binary(pixels),Json::binary(icons),held,resetId,revision};
}

inline Json registerRows(const auto& registers) {
	Json rows=Json::array();
	for (const auto& r : registers) rows.push_back({r.name,r.value,r.mask});
	return rows;
}

inline Json debugReply(const Json& cmd, const std::string& error, bool paused,
		const std::string& architecture, Json regs, Json data) {
	Json reply={debug,cmd[1],error,paused,architecture,std::move(regs)};
	if (cmd[2]=="tool") reply.push_back(std::move(data));
	return reply;
}

inline Json streamUpdate(uint8_t id, uint32_t generation, uint64_t revision, const Json& data) {
	return {update,id,generation,revision,data.is_null()?"invalid":"",data};
}

inline bool validSize(const Json& msg,size_t bytes) {
	if (!msg.is_array() || msg.empty() || bytes>maxPacketBytes) return false;
	if (bytes<=commandBytes) return true;
	return msg.size()>=5 && msg[0]==debug && msg[2]=="tool" &&
		((msg[3]=="plugin" && msg.size()==6 && msg[4].is_string() && msg[5].is_string()) ||
		 (msg[3]=="snapshotChunk" && msg.size()==6 && msg[5].is_binary()) ||
		 (msg[3]=="writeBlock" && msg.size()==7 && msg[4].is_string() &&
			msg[5].is_number_unsigned() && msg[5]<=UINT32_MAX && msg[6].is_array() &&
			!msg[6].empty() && msg[6].size()<=65536 &&
			std::all_of(msg[6].begin(),msg[6].end(),[](const Json& value){
				return value.is_number_unsigned() && value<=UINT8_MAX;
			})) ||
		 (msg[3]=="snapshotSave" && msg.size()==6 && msg[5].is_string() && bytes<=snapshotLabelBytes) ||
		 (msg[3]=="ropInject" && msg.size()==6 && msg[5].is_binary()) ||
		 (msg[3]=="ropLoad" && msg.size()==5 && msg[4].is_binary()) ||
		 (msg[3]=="ropCustomLoad" && msg.size()==5 && msg[4].is_string()) ||
			 (msg[3]=="ropCompilerCompile" && (msg.size()==5 || msg.size()==6) && msg[4].is_string() &&
				(msg.size()==5 || (msg[5].is_number_unsigned() && msg[5]<=0xffffff))) ||
			 (msg[3]=="ropCompilerDatabaseLoad" && msg.size()==5 && msg[4].is_string()) ||
			 (msg[3]=="ropCompilerDatabaseLoadNamed" && msg.size()==6 && msg[4].is_string() && msg[5].is_string()));
}

inline bool isSubscription(const Json& msg) {
	return ((msg[0]==subscribe && msg.size()>=5 && msg.size()<=8 &&
	msg[2].is_number_unsigned() && msg[2]<=UINT32_MAX &&
	msg[3].is_number_unsigned() && msg[3]>=1 && msg[3]<=maxHz && msg[4].is_string()) ||
	(msg[0]==unsubscribe && msg.size()==2)) &&
	msg[1].is_number_unsigned() && msg[1]<slots;
}

inline bool isDebugRequest(const Json& msg) {
	return msg[0] == debug && msg.size() >= 3 && msg[1].is_number_unsigned() &&
	msg[1] <= UINT32_MAX && ((msg.size()>=4 && msg[2]=="tool" && msg[3].is_string()) || (msg.size()==3 && (msg[2]=="read" || msg[2]=="step")) ||
	(msg.size()==5 && msg[2]=="write" && msg[3].is_string() &&
	msg[4].is_number_unsigned() && msg[4]<=UINT32_MAX));
}
} // namespace wire
}
