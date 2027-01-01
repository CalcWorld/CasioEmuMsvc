#pragma once

#include <array>

namespace casioemu::model_extra {
    // Keys consumed by the core. The editor offers these as suggestions;
    // ModelInfo::extra also accepts opaque model-specific keys.
    inline constexpr char CyclesPerSecond[] = "cycles_per_second";
    inline constexpr char Timer1SourceHz[] = "timer1_source_hz";
    inline constexpr char TimerCycleDivisor[] = "timer_cycle_divisor";
    inline constexpr char IceTimerScheduling[] = "ice_timer_scheduling";
    inline constexpr char LimitSpeed[] = "limit_spd";
    inline constexpr char UnpackedNibbles[] = "is_unpacked_nibbles";
    inline constexpr char TiDramBanks[] = "ti_dram_banks";
    inline constexpr char PortBInputMask[] = "port_b_input_mask";
    inline constexpr char PortBInputValue[] = "port_b_input_value";
    inline constexpr char PortCInputMask[] = "port_c_input_mask";
    inline constexpr char PortCInputValue[] = "port_c_input_value";

    inline constexpr std::array Known{
        CyclesPerSecond, Timer1SourceHz, TimerCycleDivisor, IceTimerScheduling,
        LimitSpeed, UnpackedNibbles, TiDramBanks, PortBInputMask, PortBInputValue,
        PortCInputMask, PortCInputValue
    };
}
