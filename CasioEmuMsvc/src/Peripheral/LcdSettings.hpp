#pragma once
#include "LcdPlatform.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <algorithm>
#include <array>

namespace casioemu::lcd_platform {
inline constexpr std::array<int,6> kFrameRates{15,30,60,90,120,144};
inline constexpr int kDefaultFps = 60;
inline constexpr std::size_t kSettingsBytes = 256;

inline nlohmann::json DefaultSettings() {
	return {{"ghosting",kDefaultGhosting},{"fps",kDefaultFps}};
}

inline bool ValidSettings(const nlohmann::json& value) {
	if (!value.is_object() || value.size()!=2 || !value.contains("ghosting") ||
		!value.at("ghosting").is_boolean() || !value.contains("fps") || !value.at("fps").is_number_integer()) return false;
	return std::any_of(kFrameRates.begin(),kFrameRates.end(),[&](int fps) { return value.at("fps")==fps; });
}
}
