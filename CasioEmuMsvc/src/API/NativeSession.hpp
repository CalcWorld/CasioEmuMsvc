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
#include <algorithm>
#include <vector>

namespace casioemu {
// Owned by the emulation thread. No socket or frontend objects cross this boundary.
class NativeSession {
	Emulator emu;
	IKeyboardAutomation* keyboard;
	uint64_t cpuTime, peripheralTime;
    bool cpuPending=false;
    void discardCpuDebt() {
        emu.DiscardCpuWork();
        cpuPending=false;
        cpuTime=platform::Milliseconds();
    }
public:
	CpuDebugger debugger{emu};
	DebugSession tools{emu};
	DeviceTools devices{emu};
	bool restored=false;
	// These views only change through their own commands, independently of CPU activity.
	uint64_t compilerRevision=0, snapshotRevision=0;
	IScreenFrameProvider* screen;
	IBuzzer* buzzer;
	std::vector<uint8_t> pixels, status;
	int width, height;

	static bool ValidLcdDimensions(int width, int frameHeight, bool epsSegments) {
		const int height = frameHeight - (epsSegments ? 0 : 1);
		// EPS6009 publishes a segment layout, not a view into the pixel buffer.
		constexpr size_t maxPixelBytes = 1024 * 1024;
		return width > 0 && height > 0 && size_t(width) <= maxPixelBytes / size_t(height)
			&& (epsSegments || (width <= ScreenAlphaFrame::Stride && frameHeight <= ScreenAlphaFrame::Rows));
	}

	NativeSession(const ModelInfo& model, const std::string& path, std::shared_ptr<ModelResourceStore> resources = {},
		Emulator::Storage storage = Emulator::Storage::ModelFiles)
		: emu(model, false, true, path, std::move(resources), storage) {
		keyboard = emu.chipset.QueryInterface<IKeyboardAutomation>();
		buzzer = emu.chipset.QueryInterface<IBuzzer>();
		screen = emu.chipset.QueryInterface<IScreenFrameProvider>();
		if (!keyboard || !screen) throw std::runtime_error("No keyboard or LCD provider");
		// The shared RGBA exporter pads these 96-column LCDs to 192.
		width = emu.hardware_id == HW_ES_PLUS || emu.hardware_id == HW_FX_5800P
			? 96 : screen->GetFrameWidth();
		const int frameHeight = screen->GetFrameHeight();
		const bool epsSegments = IsEpsSegmentLcd(emu.hardware_id);
		height = frameHeight - (epsSegments ? 0 : 1);
		if (!ValidLcdDimensions(width, frameHeight, epsSegments))
			throw std::runtime_error("Invalid LCD dimensions");
		const int statusCount = screen->GetStatusAlphaCount();
		if (statusCount < 0 || statusCount > ScreenAlphaFrame::Capacity)
			throw std::runtime_error("Invalid LCD status count");
		pixels.resize(size_t(width) * height);
		status.resize(statusCount);
		cpuTime = peripheralTime = casioemu::platform::Milliseconds();
	}

	Emulator& emulator() { return emu; }
	DebugEventBus& events() { return emu.debugEvents; }

    bool cpuDue(uint64_t now) {
        return !paused() && (cpuPending || now>cpuTime);
    }

	bool pump(uint64_t now, bool synchronousHooks=false, unsigned wallBudget=8) {
        emu.HostTick(now);
        const auto deadline=platform::Milliseconds()+wallBudget;
        for (int i=0; i<4 && (cpuPending || now>cpuTime); ++i) {
            // Account for real elapsed milliseconds instead of forcing
            // 20/40ms CPU bursts. Keep exact fractional cycles and hardware
            // frame quanta; break large catch-up into the old nominal spans.
            unsigned elapsed=0;
            if (!cpuPending) {
                elapsed=static_cast<unsigned>(std::min<uint64_t>(now-cpuTime,emu.timer_interval));
                cpuTime+=elapsed;
            }
            cpuPending=!emu.RunCpuSlice(cpuPending,deadline,synchronousHooks,elapsed);
            if (platform::Milliseconds()>=deadline) break;
        }
        now=platform::Milliseconds();
        // Same bounded catch-up window as before: when requested CPS exceeds
        // host capacity, discard only stale debt, never block input to catch up.
        if (now>cpuTime+250) {
            discardCpuDebt();
            // Drop stale catch-up, not the next opportunity to run. A
            // saturated CPU should keep executing at its real capacity.
            cpuTime=now-1;
        }
        if (now>=peripheralTime+25) {
            if (!paused()) emu.chipset.EmulatorTick();
            peripheralTime=now;
        }
        return cpuDue(platform::Milliseconds());
    }

	void detach(uint64_t channel) {
		devices.detach(channel);
		tools.releaseCode(channel);
	}

	void capture() {
		ScreenAlphaFrame frame;
		screen->CaptureAlpha(frame);
		const auto toByte = [](float alpha) { return uint8_t(std::clamp(int(alpha), 0, 255)); };
		const size_t firstRow = screen->GetFrameHeight() - height;
		for (int y = 0; y < height; ++y)
			for (int x = 0; x < width; ++x)
				pixels[y * width + x] = frame.pixelLayer
					? toByte(frame.alpha[(firstRow + y) * ScreenAlphaFrame::Stride + x]) : 0;
		for (size_t i = 0; i < status.size(); ++i) status[i] = toByte(frame.alpha[i]);
	}

	nlohmann::json request(const nlohmann::json& cmd) {
		const auto op=cmd.at(3).get<std::string>();
		if(op=="hardware") return devices.hardware();
		if(op=="displaySettings") {
			auto result=devices.displaySettings(cmd.at(4));
			if(!cmd.at(4).empty()) tools.changed();
			return result;
		}
		if(op=="qr") return devices.qr();
		if(op.starts_with("rop")) {
			auto result=devices.rop(cmd);
			if(op=="ropCompilerCompile" || op=="ropCompilerDatabaseLoad" ||
				op=="ropCompilerDatabaseLoadNamed" || op=="ropCompilerDatabaseUnload" ||
				op=="ropCompilerClearOutput") ++compilerRevision;
			else if(op!="rop" && op!="ropCompiler") tools.changed();
			return result;
		}
		if(op=="snapshots") return devices.tree();
		if(op=="configure"){
			if(cmd.size()!=7 || !cmd[5].is_number_unsigned() || cmd[5]>UINT32_MAX)
				throw std::invalid_argument("invalid value");
			const auto name=cmd[4].get<std::string>();
            devices.configure(name,cmd[5].get<uint32_t>());
            if(name=="cps" || name=="hz") discardCpuDebt();
			tools.changed();
			return devices.hardware();
		}
		if(op=="reload" || op=="snapshotLoad"){
			try {
				if(op=="reload") devices.reload();
				else devices.snapshot(cmd);
			} catch(...) { tools.changed(); throw; }
			discardCpuDebt();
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
			if(op=="snapshotSave" || op=="snapshotDelete" || op=="snapshotImport") ++snapshotRevision;
			return result;
		}
		return tools.request(cmd);
	}

	void key(uint8_t code, bool down) { keyboard->PressCode(code, down); }
    bool keyPressed(uint8_t code) const { return keyboard->StateOf(code).pressed; }
    void releaseAll() { keyboard->ReleaseAll(); }
#ifdef __ANDROID__
    void setVibration(std::function<void(unsigned)> callback) { emu.vibration=std::move(callback); }
    void persistStorage() { emu.chipset.PersistStorage(); }
#endif
	bool paused() { return emu.GetPaused(); }
	bool step() { return DebuggerFor(emu).Run(DebugRun::StepInto); }
	void pause(bool value) { tools.pause(value); if(value) discardCpuDebt(); }
	void reset() { keyboard->ReleaseAll(); emu.chipset.Reset(); discardCpuDebt(); }
};
}

