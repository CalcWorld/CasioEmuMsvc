#pragma once

namespace casioemu::lcd_platform {

// History capture and scan reporting need native support. Time-based pixel
// response also works from samples alone, including the single-threaded web core.
#if defined(CASIOEMU_CORE_WEB) || defined(__EMSCRIPTEN__) || defined(__ANDROID__)
inline constexpr bool kNativeHistory = false;
inline constexpr bool kDefaultGhosting = false;
#else
inline constexpr bool kNativeHistory = true;
inline constexpr bool kDefaultGhosting = true;
#endif

// One core per process. Native workers change this under the LCD settings lock.
inline bool ghosting = kDefaultGhosting;

} // namespace casioemu::lcd_platform
