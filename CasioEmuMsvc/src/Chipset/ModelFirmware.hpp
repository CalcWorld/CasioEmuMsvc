#pragma once

#include "Models/ModelExtraKeys.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include "ModelInfo.h"

namespace casioemu {
inline constexpr std::size_t Fx5800PFlashBytes = 0x80000;
inline constexpr std::size_t EpsFlashBytes = 0x10000;
inline constexpr std::size_t EpsMaximumRomWords = 96 * 1024;
inline constexpr std::size_t T4xRomWords = 65536;

inline constexpr bool ValidT4xRomSize(std::uintmax_t bytes) {
    return bytes != 0 && bytes % 2 == 0 && bytes / 2 <= T4xRomWords;
}

inline bool UnpackedEpsRom(const ModelInfo& model) {
    const auto it = model.extra.find(model_extra::UnpackedNibbles);
    return it != model.extra.end() && it->second != "0" && it->second != "false";
}

inline constexpr bool ValidEpsRomSize(std::uintmax_t bytes, bool unpacked) {
    const auto width = unpacked ? 4 : 2;
    return bytes != 0 && bytes % width == 0 && bytes / width <= EpsMaximumRomWords;
}

inline bool ValidEpsNibbles(std::span<const unsigned char> bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](auto byte) { return byte <= 0x0f; });
}
}
