#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "DebugSnapshots.hpp"
#include "Core/RuntimeState.hpp"
#include "Peripheral/OrdinaryLcdHistory.hpp"
#include "Peripheral/ScreenGate.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>

namespace casioemu {

inline bool HasNxDeviceControls(const Emulator& emu) {
	return !emu.chipset.epscpu && !emu.chipset.t4x;
}

inline std::optional<uint32_t> DebugClockFromExponent(uint32_t exponent) {
	if (exponent < 1 || exponent > 28) return {};
	return uint32_t{1} << exponent;
}

// Manual debugger vectors, not a claim that the model has this many IRQ sources.
inline bool IsDebugIrqVector(uint32_t value) { return value >= 5 && value < 64; }

struct DeviceDisplaySettings {
	int threshold;
	float brightness;
	int buffer;
	bool fading;
	float blending;
	bool residual;
	float residual_alpha;
	bool audio;
};
struct HardwareDebugState {
	uint64_t cycles_per_second;
	bool reference_speed, nx_controls;
	uint8_t pd;
	DeviceDisplaySettings display;
};
inline HardwareDebugState ReadDebugHardware(Emulator& emu) {
	const std::lock_guard lock(emu.access_mx);
	const auto gate = screen_gate::Get();
	return {emu.cycles.cycles_per_second, bool(emu.chipset.t4x), HasNxDeviceControls(emu),
		static_cast<uint8_t>(emu.ModelDefinition.pd_value),
		{gate.flashing_threshold,screen_flashing_brightness_coeff,screen_buffer_select,
			gate.fading_enabled,screen_fading_blending_coefficient, screen_residual_enabled,
			screen_residual_alpha_scale,audio_enable}};
}

inline void SetDebugClockHz(Emulator& emu, uint32_t hz) {
	const std::lock_guard lock(emu.access_mx);
	emu.cycles.Setup(hz,emu.cycles.timer_interval);
}

enum class HardwareDebugControl { Threshold, Brightness, Buffer, Pd, Irq };
inline bool SetDebugHardware(Emulator& emu, HardwareDebugControl control, double value) {
	const std::lock_guard lock(emu.access_mx);
	if (!HasNxDeviceControls(emu) || !std::isfinite(value)) return false;
	if (control != HardwareDebugControl::Brightness && std::floor(value) != value) return false;
	switch(control) {
	case HardwareDebugControl::Threshold:
		if (value < 0 || value > 63) return false;
		screen_gate::SetFlashingThreshold(static_cast<int>(value));
		return true;
	case HardwareDebugControl::Brightness: {
		if (value < 1 || value > 8) return false;
		ordinary_lcd_history::UntrackedChange change;
		screen_flashing_brightness_coeff=static_cast<float>(value);
		return true;
	}
	case HardwareDebugControl::Buffer: {
		if (value < 0 || value > 2) return false;
		ordinary_lcd_history::UntrackedChange change;
		screen_buffer_select=static_cast<int>(value);
		return true;
	}
	case HardwareDebugControl::Pd:
		if (value < 0 || value > 255) return false;
		emu.ModelDefinition.pd_value=static_cast<uint8_t>(value);
		return true;
	case HardwareDebugControl::Irq:
		if (value < 0 || value >= 64 || !IsDebugIrqVector(static_cast<uint32_t>(value))) return false;
		emu.chipset.RaiseMaskable(static_cast<size_t>(value));
		return true;
	}
	return false;
}

// The v2 plugin accepts a whole display configuration and clamps its legacy
// members; dedicated UI/HTTP controls reject invalid individual requests above.
inline void SetDebugDisplay(Emulator& emu, const DeviceDisplaySettings& settings) {
	const std::lock_guard lock(emu.access_mx);
	ordinary_lcd_history::UntrackedChange change;
	screen_gate::Set({std::clamp(settings.threshold,0,63),settings.fading});
	screen_flashing_brightness_coeff=std::clamp(settings.brightness,1.0f,8.0f);
	screen_buffer_select=std::clamp(settings.buffer,0,2);
	screen_fading_blending_coefficient=settings.blending;
	screen_residual_enabled=settings.residual;
	screen_residual_alpha_scale=settings.residual_alpha;
	audio_enable=settings.audio;
}

inline bool DebugReloadRom(Emulator& emu, std::string& error) {
	const std::lock_guard lock(emu.access_mx);
	const auto paused=emu.GetPaused();
	emu.SetPaused(true);
	struct RestorePause { Emulator& emu; bool paused; ~RestorePause() { emu.SetPaused(paused); } } restore{emu,paused};
	if (!emu.chipset.ReloadRom(error)) return false;
	NotifyDebugStateRestored(emu);
	return true;
}

inline bool SupportsDebugQr(HardwareId hw) { return hw==HW_CLASSWIZ || hw==HW_CLASSWIZ_II; }

inline auto ReadDebugQr(Emulator& emu) {
	const std::lock_guard lock(emu.access_mx);
	if (SupportsDebugQr(emu.hardware_id)) emu.qr_code.Poll(emu);
	return emu.qr_code.GetState();
}

} // namespace casioemu
