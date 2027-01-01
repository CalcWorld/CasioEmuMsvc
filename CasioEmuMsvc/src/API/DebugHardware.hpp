#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "DebugSnapshots.hpp"
#include "DebugConstraints.hpp"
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
	if (!debug_constraints::clockExponent.contains(exponent)) return {};
	return uint32_t{1} << exponent;
}

// Manual debugger vectors, not a claim that the model has this many IRQ sources.
inline bool IsDebugIrqVector(uint32_t value) { return debug_constraints::irq.contains(value); }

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
		if (!debug_constraints::threshold.contains(value)) return false;
		screen_gate::SetFlashingThreshold(static_cast<int>(value));
		return true;
	case HardwareDebugControl::Brightness: {
		if (!debug_constraints::brightness.contains(value)) return false;
		ordinary_lcd_history::UntrackedChange change;
		screen_flashing_brightness_coeff=static_cast<float>(value);
		return true;
	}
	case HardwareDebugControl::Buffer: {
		if (!debug_constraints::buffer.contains(value)) return false;
		ordinary_lcd_history::UntrackedChange change;
		screen_buffer_select=static_cast<int>(value);
		return true;
	}
	case HardwareDebugControl::Pd:
		if (!debug_constraints::pd.contains(value)) return false;
		emu.ModelDefinition.pd_value=static_cast<uint8_t>(value);
		return true;
	case HardwareDebugControl::Irq:
		if (!debug_constraints::irq.contains(value)) return false;
		emu.chipset.RaiseMaskable(static_cast<size_t>(value));
		return true;
	}
	return false;
}

inline void SetDebugDisplay(Emulator& emu, const DeviceDisplaySettings& settings) {
	const std::lock_guard lock(emu.access_mx);
	ordinary_lcd_history::UntrackedChange change;
	screen_gate::Set({std::clamp(settings.threshold,debug_constraints::threshold.min,debug_constraints::threshold.max),settings.fading});
	screen_flashing_brightness_coeff=std::clamp(settings.brightness,debug_constraints::brightness.min,debug_constraints::brightness.max);
	screen_buffer_select=std::clamp(settings.buffer,debug_constraints::buffer.min,debug_constraints::buffer.max);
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
