#include "Desktop/Frontend.hpp"
#include "HwController.h"
#include "API/DebugHardware.hpp"
#include <bit>
#include "../Config.hpp"
#include "Ui.hpp"
#include "imgui/imgui.h"
#include "Chipset.hpp"
#include "CodeViewer.hpp"
#include "Localization.h"
#include "ModelInfo.h"
#include <algorithm>
#include <cstdint>
#include <cmath>
void HwController::RenderCore() {
	using Control = casioemu::HardwareDebugControl;
	namespace limits=casioemu::debug_constraints;
	const auto hardware = casioemu::ReadDebugHardware(*m_emu);
	UIHelpers::SectionHeader("Display");

#ifndef CASIOEMU_CORE_WEB
	if (auto* frontend = casioemu::DesktopFrontend::For(*m_emu)) {
		if (ImGui::Button("ScreenshotBtn"_lc)) {
			frontend->screenshot_requested.store(true);
		}
		ImGui::SameLine();
		if (ImGui::Button("PopUpScreenBtn"_lc)) {
			frontend->mirroring_requested.store(true);
		}
		ImGui::SameLine();
		const bool recording = frontend->recording_active.load();
		if (UIHelpers::ButtonWithShortcut(recording ? "RecordStopBtn"_lc : "RecordStartBtn"_lc, "Ctrl+F12")) {
			if (recording) {
				frontend->recording_stop_requested.store(true);
			}
			else {
				frontend->recording_requested.store(true);
			}
		}
		if (recording) {
			ImGui::SameLine();
			ImGui::Text("RecordStatus"_lc, frontend->recording_frame_count.load());
		}
		int capture_scale = std::max(1, frontend->capture_scale.load());
		bool capture_scale_changed = false;
		ImGui::PushID("HwController.CaptureScale");
		if (ImGui::Button("-", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
			capture_scale--;
			capture_scale_changed = true;
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
		if (ImGui::InputInt("##Value", &capture_scale, 0, 0)) {
			capture_scale_changed = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("+", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
			capture_scale++;
			capture_scale_changed = true;
		}
		ImGui::PopID();
		ImGui::SameLine();
		ImGui::TextUnformatted("HwController.CaptureScale"_lc);
		if (capture_scale_changed) {
			frontend->capture_scale.store(std::max(1, capture_scale));
		}
		else if (capture_scale != frontend->capture_scale.load()) {
			frontend->capture_scale.store(capture_scale);
		}
		uint32_t capture_background = frontend->capture_background_rgb.load();
		float capture_background_color[3] = {
			static_cast<float>((capture_background >> 16) & 0xff) / 255.0f,
			static_cast<float>((capture_background >> 8) & 0xff) / 255.0f,
			static_cast<float>(capture_background & 0xff) / 255.0f};
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
		if (ImGui::ColorEdit3("HwController.CaptureBackground"_lc, capture_background_color)) {
			const auto channel = [](float value) {
				return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(value * 255.0f)), 0, 255));
			};
			frontend->capture_background_rgb.store((channel(capture_background_color[0]) << 16) |
				(channel(capture_background_color[1]) << 8) |
				channel(capture_background_color[2]));
		}
	}
#endif

	if (hardware.nx_controls) {
		int threshold = hardware.display.threshold;
		if (ImGui::SliderInt("HwController.Value1"_lc, &threshold, limits::threshold.min, limits::threshold.max))
			casioemu::SetDebugHardware(*m_emu,Control::Threshold,threshold);
		float brightness = hardware.display.brightness;
		if (ImGui::SliderFloat("HwController.Value2"_lc, &brightness, limits::brightness.min, limits::brightness.max))
			casioemu::SetDebugHardware(*m_emu,Control::Brightness,brightness);
		int buffer = hardware.display.buffer;
		if (ImGui::SliderInt("HwController.ScreenBufferSelect"_lc, &buffer, limits::buffer.min, limits::buffer.max))
			casioemu::SetDebugHardware(*m_emu,Control::Buffer,buffer);
	}

	UIHelpers::SectionHeader("CPU & Performance");

	constexpr int minCps=limits::clockExponent.min,maxCps=limits::clockExponent.max;
	int cps = std::clamp(static_cast<int>(std::bit_width(hardware.cycles_per_second))-1,minCps,maxCps);
	if (ImGui::SliderInt("HwController.CPS"_lc, &cps, minCps, maxCps, "2^%d CPS")) {
		if (auto hz = casioemu::DebugClockFromExponent(cps)) casioemu::SetDebugClockHz(*m_emu,*hz);
	}
	if (hardware.reference_speed)
		ImGui::Text("Reference speed: %.3fx", double(hardware.cycles_per_second) / 1000000.0);
	else
		ImGui::Text("%.6f MHz", double(hardware.cycles_per_second) / 1024 / 1024);

	ImGui::Spacing();
	
	if (hardware.nx_controls) {
		bool pdx[8];
		int pd = hardware.pd;

		// Initialize pdx array based on the initial value of pd
		for (int i = 0; i < 8; i++) {
			pdx[i] = (pd & (1 << i)) != 0;
		}

		bool changed = false;
		ImGui::Text("PD Register:");
		if (ImGui::BeginTable("##pd_table", 9, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoHostExtendX | ImGuiTableFlags_BordersOuter)) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled(" Bit");
			for (int i = 0; i < 8; ++i) {
				ImGui::TableNextColumn();
				ImGui::Text("  %d", i);
			}

			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled(" Val");
			for (int i = 0; i < 8; ++i) {
				ImGui::TableNextColumn();
				ImGui::PushID(i);
				if (ImGui::Checkbox("##pd_bit", &pdx[i])) {
					changed = true;
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
		}

		if (changed) {
			pd = 0;
			for (int i = 0; i < 8; i++) {
				if (pdx[i]) {
					pd |= (1 << i);
				}
			}
			casioemu::SetDebugHardware(*m_emu,Control::Pd,pd);
		}

		ImGui::Spacing();

		static int irq = limits::irq.min;
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
		ImGui::InputInt("##irqid", &irq);
		ImGui::SameLine();
		if (ImGui::Button("HwController.Interrupt"_lc)) {
			casioemu::SetDebugHardware(*m_emu,Control::Irq,irq);
		}
	}

	UIHelpers::SectionHeader("Advanced");
	
	if (ImGui::Button("HwController.HotReload"_lc)) {
		std::string error;
		if (!casioemu::DebugReloadRom(*m_emu,error)) {
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,
				"HwController.HotReload"_lc, error.c_str(), window);
		}
	}
}
