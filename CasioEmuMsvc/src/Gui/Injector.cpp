#include "Injector.hpp"
#include "Chipset/Chipset.hpp"
#include "Config.hpp"
#include "Models.h"
#include "Peripheral/BatteryBackedRAM.hpp"
#include "Theme.h"
#include "Ui.hpp"
#ifdef CASIOEMU_CORE_WEB
#include "WebDebuggerGui.h"
#endif
#include "hex.hpp"
#include "imgui/imgui.h"
#include <Gui.h>
#include <Localization.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

Injector::Injector() : UIWindow("Rop"), needsReload(false), isReloading(false), isShuttingDown(false) {
	injectors.push_back(InjectorData());
	injectionFilePath = ThemeManager::Instance().Settings().injectionFilePath;
	InitCustomInjectionsFile();
#ifndef CASIOEMU_CORE_WEB
	AsyncLoadCustomInjections();
#endif
}

Injector::~Injector() {
	isShuttingDown.store(true);

	if (reloadThread.joinable()) {
		reloadThread.join();
	}
}

std::string Injector::GetFileModifiedTime(const std::string& filepath) {
	try {
		auto ftime = std::filesystem::last_write_time(filepath);
		auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
		return std::to_string(std::chrono::system_clock::to_time_t(sctp));
	}
	catch (...) {
		return "";
	}
}

void Injector::AsyncLoadCustomInjections() {
	try {
		if (isShuttingDown.load()) {
			return;
		}

		if (reloadThread.joinable()) {
			reloadThread.join();
		}

		reloadThread = std::thread([this]() {
			try {
				if (!isShuttingDown.load()) {
					BackgroundReload();
				}
			}
			catch (...) {
				// Catch exceptions
			}
		});
	}
	catch (...) {
		// Thread creation error handling
	}
}

void Injector::InitCustomInjectionsFile() {
	const std::filesystem::path filepath = injectionFilePath;
	if (filepath.has_parent_path()) {
		std::filesystem::create_directories(filepath.parent_path());
	}

	if (std::filesystem::exists(filepath)) {
		return;
	}

	const auto template_content=casioemu::rop::injectionTemplate;
	try {
		std::ofstream file(filepath);
		if (!file) {
			throw std::runtime_error("Failed to create injection template file");
		}
		file << template_content;
		file.close();
#ifdef CASIOEMU_CORE_WEB
		WebDebuggerRequestFsSync();
#endif
	}
	catch (const std::exception& e) {
		// Handle error
	}
}

void Injector::BackgroundReload() {
	try {
		if (isShuttingDown.load()) {
			return;
		}

		if (isReloading.exchange(true)) {
			return; // If it is reloading then exit
		}

		std::string currentModTime;
		try {
			currentModTime = GetFileModifiedTime(injectionFilePath);
		}
		catch (...) {
			isReloading.store(false);
			return;
		}

		if (currentModTime == lastModifiedTime && !needsReload) {
			isReloading.store(false);
			return;
		}

		if (isShuttingDown.load()) {
			isReloading.store(false);
			return;
		}

		std::string content;
		try {
			std::ifstream file(injectionFilePath, std::ios::binary);
			if (!file.is_open()) {
				isReloading.store(false);
				return;
			}

			content = std::string(
				(std::istreambuf_iterator<char>(file)),
				std::istreambuf_iterator<char>());
			file.close();
		}
		catch (...) {
			isReloading.store(false);
			return;
		}

		if (isShuttingDown.load()) {
			isReloading.store(false);
			return;
		}

		try {
			std::lock_guard<std::mutex> lock(injectionMutex);
			if (ParseCustomInjections(content)) {
				lastModifiedTime = currentModTime;
				needsReload = false;
			}
		}
		catch (...) {
			// Handling analysis errors
		}
	}
	catch (...) {
		// Catch any exception
	}
	isReloading.store(false);
}

bool Injector::ParseCustomInjections(const std::string& content) {
	auto parsed=casioemu::rop::InjectionParser(content).parse();
	if (parsed.empty()) return false;
	customInjections=std::move(parsed);
	return true;
}

bool Injector::ApplyInjection(const casioemu::rop::CustomInjection& inj, bool& show_info, std::string& info_msg) {
	try {
		for (const auto& pair : inj.pairs) {
			for (size_t i = 0; i < pair.data_bytes.size(); ++i) {
				me_mmu->WriteData(pair.addr_value + i, pair.data_bytes[i]);
			}
		}

		char buf[256];
		snprintf(buf, sizeof(buf), "Rop.CustomInjectApplied"_lc, inj.name.c_str());
		SetFeedback(buf, false);
		show_info = false;
		return true;
	}
	catch (const std::exception& e) {
		char buf[256];
		snprintf(buf, sizeof(buf), "Rop.CustomInjectError"_lc, inj.name.c_str());
		SetFeedback(buf, true);
		show_info = false;
		return false;
	}
}

void Injector::RenderCustomInjectTab(bool& show_info, std::string& info_msg) {
	ImGui::TextUnformatted(("Rop.CurrentInjectFile"_l + ": " + injectionFilePath).c_str());

	static bool autoCheckFileChanges = true;
	if (ImGui::Checkbox("Rop.AutoReload"_lc, &autoCheckFileChanges)) {
		if (autoCheckFileChanges) {
			needsReload = true;
		}
	}

	ImGui::SameLine();
	if (ImGui::Button("Rop.ReloadCustomInjects"_lc)) {
		if (!isReloading.load() && !isShuttingDown.load()) {
			std::string currentFilePath = ThemeManager::Instance().Settings().injectionFilePath;
			if (currentFilePath != injectionFilePath) {
				injectionFilePath = currentFilePath;
			}
			needsReload = true;

			AsyncLoadCustomInjections();

			SetFeedback("Rop.CustomInjectReloading"_l, false);
			show_info = false;
		}
	}

	if (isReloading.load()) {
		ImGui::SameLine();
		ImGui::TextUnformatted("Rop.Loading"_lc);
	}

	ImGui::Separator();

	for (size_t index=0;index<customInjections.size();++index) {
		const auto& inj=customInjections[index];
		ImGui::PushID(static_cast<int>(index));
		if (ImGui::CollapsingHeader(inj.name.c_str())) {
			ImGui::Text("%s:", "Rop.Address"_lc);
			for (const auto& pair : inj.pairs) {
				std::string displayAddr = pair.address;
				if (displayAddr.substr(0, 2) != "0x" && displayAddr.substr(0, 2) != "0X") {
					displayAddr = "0x" + displayAddr;
				}
				ImGui::BulletText("%s", displayAddr.c_str());
			}

			if (ImGui::Button((inj.name + "##inject").c_str())) {
				ApplyInjection(inj, show_info, info_msg);
			}

			ImGui::Separator();
		}
		ImGui::PopID();
	}

	if (autoCheckFileChanges && !isReloading.load() && !isShuttingDown.load()) {
		std::string currentModTime = GetFileModifiedTime(injectionFilePath);
		if (currentModTime != lastModifiedTime) {
			needsReload = true;
			AsyncLoadCustomInjections();
		}
	}
}

void Injector::RenderInjectorTab(InjectorData& inj, int index, bool& show_info, std::string& info_msg) {
	auto valid_hex = [](char c) {
		return (c >= '0' && c <= '9') ||
			   (c >= 'a' && c <= 'f') ||
			   (c >= 'A' && c <= 'F');
	};

	ImGui::TextUnformatted("Rop.InjectAddr"_lc);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	ImGui::InputText(("##addr" + std::to_string(index)).c_str(), inj.addr, 10);

	if (ImGui::Button(("Rop.Paste"_l + "##" + std::to_string(index)).c_str())) {
		if (ImGui::GetClipboardText() != nullptr) {
			strncpy(inj.data, ImGui::GetClipboardText(), sizeof(inj.data) - 1);
			inj.data[sizeof(inj.data) - 1] = '\0';
		}
	}
	ImGui::SameLine();
	if (ImGui::Button(("Rop.Clear"_l + "##" + std::to_string(index)).c_str())) {
		memset(inj.data, 0, sizeof(inj.data));
	}

	ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
	ImGui::InputTextMultiline(
		("##hex" + std::to_string(index)).c_str(),
		inj.data,
		IM_ARRAYSIZE(inj.data) - 1,
		ImVec2(-1, ImGui::GetTextLineHeight() * 8));

	if (ImGui::Button(("Rop.Inject"_l + "##" + std::to_string(index)).c_str())) {
		auto plc = strtol(inj.addr, 0, 16);
		size_t i = 0, j = 0;
		char hex_buf[3];

		while (inj.data[i] != '\0' && inj.data[i + 1] != '\0') {
			if (inj.data[i] == ';' || inj.data[i + 1] == ';') {
				for (;; ++i) {
					if (inj.data[i] == '\0')
						goto exit;
					if (inj.data[i] == '\n') {
						++i;
						break;
					}
				}
			}
			else {
				if (!(valid_hex(inj.data[i]) && valid_hex(inj.data[i + 1]))) {
					++i;
					continue;
				}
				hex_buf[0] = inj.data[i];
				hex_buf[1] = inj.data[i + 1];
				hex_buf[2] = '\0';
				uint8_t byte = strtoul(hex_buf, nullptr, 16);
				me_mmu->WriteData(plc + j, byte);
				i += 2;
				++j;
			}
		}
	exit:
		char buf[128];
		snprintf(buf, sizeof(buf), "✔ Injected %zu bytes at 0x%05X", j, (unsigned int)plc);
		SetFeedback(buf, false);
		show_info = false;
	}
}

void Injector::RenderCore() {
	static int range = 64;
	static char buf[10] = {0};
	static MemoryEditor editor;
	static bool show_info = false;
	static std::string info_msg;
	if (!initialLoadRequested) {
		initialLoadRequested = true;
		AsyncLoadCustomInjections();
	}
	if (!m_emu || !me_mmu || !n_ram_buffer) {
		ImGui::TextDisabled("Injector is unavailable until the emulator RAM is ready.");
		return;
	}
	auto inputbase = m_emu->hardware_id == casioemu::HardwareId::HW_CLASSWIZ_II ? 0x9268 : 0xD180;
	char* base_addr = n_ram_buffer - casioemu::GetRamBaseAddr(m_emu->hardware_id);

	// Check if injection file path has changed in settings
	std::string currentFilePath = ThemeManager::Instance().Settings().injectionFilePath;
	if (currentFilePath != injectionFilePath) {
		injectionFilePath = currentFilePath;
		InitCustomInjectionsFile();
		needsReload = true;
		if (!isReloading.load()) {
			AsyncLoadCustomInjections();
		}
	}

	if (ImGui::BeginTabBar("Rop.TabBar"_lc)) {
		if (ImGui::BeginTabItem("Rop.XAnMode"_lc)) {
			ImGui::TextUnformatted("Rop.InputSize"_lc);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(80);
			ImGui::InputText("##off", buf, 9);
			ImGui::SameLine();

			if (ImGui::Button("Rop.InputAn"_lc)) {
				int off = atoi(buf);
				if (off > 100) {
					memset(base_addr + inputbase, 0x31, 100);
					memset(base_addr + inputbase + 100, 0xa6, 1);
					memset(base_addr + inputbase + 101, 0x31, off - 100);
				}
				else {
					memset(base_addr + inputbase, 0x31, off);
				}
				*(base_addr + inputbase + off) = 0xfd;
				*(base_addr + inputbase + off + 1) = 0x20;
				SetFeedback("✔ " + "Rop.AnInputed"_l, false);
				show_info = false;
			}

			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Rop.InjectHex"_lc)) {
			if (ImGui::Button("Rop.AddInjector"_lc)) {
				injectors.push_back(InjectorData());
			}

			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
			for (size_t i = 0; i < injectors.size(); i++) {
				ImGui::PushID(static_cast<int>(i));

				std::string header = "Rop.InjectorNum"_l + " " + std::to_string(i + 1);

				if (injectors.size() > 1) {
					if (ImGui::Button(("Rop.RemoveInjector"_l + "##" + std::to_string(i)).c_str())) {
						injectors.erase(injectors.begin() + i);
						ImGui::PopID();
						break;
					}
				}

				if (ImGui::CollapsingHeader(header.c_str())) {
					RenderInjectorTab(injectors[i], i, show_info, info_msg);
				}

				ImGui::PopID();
			}

			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Rop.Input"_lc)) {
			ImGui::BeginChild("RopInput");
			editor.DrawContents(data_buf, range);
			ImGui::EndChild();

			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
			ImGui::SliderInt("Rop.InputSize"_lc, &range, 64, 1024);

			if (ImGui::Button("Rop.LoadToInputArea"_lc)) {
				memcpy(base_addr + inputbase, data_buf, range);
				SetFeedback("✔ " + "Rop.LoadedTip"_l, false);
				show_info = false;
			}

			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Rop.CustomInject"_lc)) {
			RenderCustomInjectTab(show_info, info_msg);
			ImGui::EndTabItem();
		}

		ImGui::EndTabBar();
	}

	if (ImGui::GetTime() - feedback_time < 3.0) {
		ImGui::Separator();
		ImGui::PushStyleColor(ImGuiCol_Text, is_feedback_error ? UIHelpers::kColorError : UIHelpers::kColorSuccess);
		ImGui::TextUnformatted(feedback_msg.c_str());
		ImGui::PopStyleColor();
	}

	if (show_info) {
		ImGui::OpenPopup("Rop.InfoPopup"_lc);
	}

	if (ImGui::BeginPopupModal("Rop.InfoPopup"_lc, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		ImGui::TextUnformatted(info_msg.c_str());
		if (ImGui::Button("Button.Positive"_lc)) {
			show_info = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}
