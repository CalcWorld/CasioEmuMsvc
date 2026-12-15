#pragma once
#include "Platform/Clock.hpp"
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Peripheral/Keyboard.hpp"
#include "Peripheral/Audio.h"
#include "Peripheral/Screen.hpp"
#include "DebugSession.hpp"
#include "DeviceTools.hpp"
#include <stdexcept>
#include <vector>

namespace casioemu {
// Owned by the emulation thread. No socket or frontend objects cross this boundary.
class NativeSession {
	Emulator emu;
	IKeyboardAutomation* keyboard;
	std::vector<uint8_t> rgba;
	uint64_t cpuTime, peripheralTime;
public:
	CpuDebugger debugger{emu};
	DebugSession tools{emu};
	DeviceTools devices{emu};
	bool restored=false;
	IScreenFrameProvider* screen;
	IBuzzer* buzzer;
	std::vector<uint8_t> pixels, status;
	int width, height;

	NativeSession(const ModelInfo& model, const std::string& path)
		: emu(model, false, true, path) {
		keyboard = emu.chipset.QueryInterface<IKeyboardAutomation>();
		buzzer = emu.chipset.QueryInterface<IBuzzer>();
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
		cpuTime = peripheralTime = casioemu::platform::Milliseconds();
	}

	void pump(uint64_t now) {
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

	nlohmann::json request(const nlohmann::json& cmd) {
		const auto op=cmd.at(3).get<std::string>();
		if(op=="hardware") return devices.hardware();
		if(op=="qr") return devices.qr();
		if(op.starts_with("rop")) {
			auto result=devices.rop(cmd);
			if(op!="rop") tools.changed();
			return result;
		}
		if(op=="snapshots") return devices.tree();
		if(op=="configure"){
			if(cmd.size()!=7 || !cmd[5].is_number_unsigned() || cmd[5]>UINT32_MAX)
				throw std::invalid_argument("invalid value");
			devices.configure(cmd[4].get<std::string>(),cmd[5].get<uint32_t>());
			tools.changed();
			return devices.hardware();
		}
		if(op=="reload" || op=="snapshotLoad"){
			try {
				if(op=="reload") devices.reload();
				else devices.snapshot(cmd);
			} catch(...) { tools.changed(); throw; }
			keyboard->ReleaseAll();
			if(devices.nx()) emu.chipset.cpu.stack.get()->clear();
			tools.reset();
			restored=true;
			return true;
		}
		if(op.starts_with("snapshot")){
			std::vector<uint8_t> preview;
			if(op=="snapshotSave"){
				// Keep the original LCD and status alpha planes for frontend rendering.
				capture();
				preview={'L','C','D',1};
				preview.insert(preview.end(),pixels.begin(),pixels.end());
				preview.insert(preview.end(),status.begin(),status.end());
			}
			auto result=devices.snapshot(cmd,std::move(preview));
			if(op=="snapshotSave" || op=="snapshotDelete" || op=="snapshotImport") tools.changed();
			return result;
		}
		return tools.request(cmd);
	}

	void key(uint8_t code, bool down) { keyboard->PressCode(code, down); }
	bool paused() { return emu.GetPaused(); }
	void pause(bool value) { tools.pause(value); }
	void reset() { keyboard->ReleaseAll(); emu.chipset.Reset(); tools.reset(); }
};
}

