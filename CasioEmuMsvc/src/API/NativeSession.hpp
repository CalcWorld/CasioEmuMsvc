#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Peripheral/Keyboard.hpp"
#include "Peripheral/Screen.hpp"
#include "DebugSession.hpp"
#include <stdexcept>
#include <vector>

namespace casioemu {
// Owned by the emulation thread. No socket or frontend objects cross this boundary.
class NativeSession {
	Emulator emu;
	IKeyboardAutomation* keyboard;
	std::vector<uint8_t> rgba;
	Uint64 cpuTime, peripheralTime;
public:
	CpuDebugger debugger{emu};
	DebugSession tools{emu};
	IScreenFrameProvider* screen;
	std::vector<uint8_t> pixels, status;
	int width, height;

	NativeSession(const ModelInfo& model, const std::string& path)
		: emu(model, false, true, path) {
		keyboard = emu.chipset.QueryInterface<IKeyboardAutomation>();
		screen = emu.chipset.QueryInterface<IScreenFrameProvider>();
		if (!keyboard || !screen) throw std::runtime_error("No keyboard or LCD provider");
		// The shared RGBA exporter pads these 96-column LCDs to 192.
		width = emu.hardware_id == HW_ES_PLUS || emu.hardware_id == HW_FX_5800P
			? 96 : screen->GetFrameWidth();
		height = screen->GetFrameHeight() - (emu.hardware_id == HW_EPS6009 ? 0 : 1);
		if (width <= 0 || height <= 0) throw std::runtime_error("Invalid LCD dimensions");
		rgba.resize(size_t(screen->GetFrameWidth()) * screen->GetFrameHeight() * 4);
		pixels.resize(size_t(width) * height);
		status.resize(screen->GetStatusAlphaCount());
		cpuTime = peripheralTime = SDL_GetTicks64();
	}

	void pump(Uint64 now) {
		for (int i = 0; i < 4 && now >= cpuTime + emu.timer_interval; ++i) {
			emu.TimerCallback();
			cpuTime += emu.timer_interval;
		}
		if (now > cpuTime + 250) cpuTime = now;
		if (now >= peripheralTime + 25) {
			if (!paused()) emu.chipset.EmulatorTick();
			peripheralTime = now;
		}
	}

	void capture() {
		screen->UpdateFrameAlpha();
		screen->WriteFrameRgba(rgba.data(), 0, 0, 0);
		const size_t stride = size_t(screen->GetFrameWidth()) * 4;
		size_t offset = rgba.size() - height * stride;
		for (int y = 0; y < height; ++y, offset += stride)
			for (int x = 0; x < width; ++x)
				pixels[y * width + x] = rgba[offset + 4 * x + 3];
		screen->WriteStatusAlpha(status.data(), int(status.size()));
	}

	void key(uint8_t code, bool down) { keyboard->PressCode(code, down); }
	bool paused() { return emu.GetPaused(); }
	void pause(bool value) { tools.pause(value); }
	void reset() { keyboard->ReleaseAll(); emu.chipset.Reset(); tools.reset(); }
};
}

