#pragma once
#include <cstddef>

namespace casioemu::library {
inline constexpr std::size_t maxImportBytes = 256 * 1024 * 1024;
inline constexpr std::size_t maxImportManifestBytes = 64 * 1024;
inline constexpr std::size_t maxImportFiles = 128;
}
