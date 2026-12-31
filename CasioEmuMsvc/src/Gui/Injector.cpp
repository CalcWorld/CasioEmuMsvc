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

Injector::Injector() : UIWindow("Rop"), needsReload(true), isReloading(false), isShuttingDown(false) {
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

std::optional<Injector::FileTime> Injector::GetFileModifiedTime(const std::string& filepath) {
	std::error_code error;
	auto modified = std::filesystem::last_write_time(filepath, error);
	if (error) return std::nullopt;
	return modified;
}

void Injector::ConsumeReload() {
	std::optional<ReloadResult> result;
	{
		std::lock_guard lock(injectionMutex);
		result.swap(pendingReload);
	}
	if (!result || result->path != injectionFilePath) return;
	if (result->state == ReloadState::Loaded)
		customInjections = std::move(result->entries);
	// Record every checked file version, including an empty or malformed one.
	// A manual reload can still retry it without a modification.
	checkedReload = std::move(*result);
}

void Injector::AsyncLoadCustomInjections() {
	if (isShuttingDown.load() || isReloading.load()) return;
	ConsumeReload();
	const auto path = injectionFilePath;
	const auto modified = GetFileModifiedTime(path);
	if (!needsReload && checkedReload.path == path && checkedReload.modified == modified)
		return;

	needsReload = false;
	isReloading.store(true);
	try {
		if (reloadThread.joinable()) reloadThread.join();
		reloadThread = std::thread([this, path, modified]() {
			try {
				BackgroundReload(path, modified);
			}
			catch (...) {
				// Never let a background exception escape the reader thread.
			}
			isReloading.store(false);
		});
	}
	catch (...) {
		isReloading.store(false);
		checkedReload = {path, modified, ReloadState::ReadFailed};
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

void Injector::BackgroundReload(const std::string& path, std::optional<FileTime> modified) {
	if (isShuttingDown.load()) return;
	ReloadResult result{path, modified, ReloadState::ReadFailed};
	try {
		std::ifstream file(path, std::ios::binary);
		if (file) {
			std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			if (!file.bad()) {
				result.entries = casioemu::rop::InjectionParser(content).parse();
				result.state = result.entries.empty() ? ReloadState::Empty : ReloadState::Loaded;
			}
		}
	}
	catch (const casioemu::rop::ParseError& error) {
		result.state = ReloadState::Invalid;
		result.error = error;
	}
	catch (...) {
		result.state = ReloadState::ReadFailed;
	}
	if (isShuttingDown.load()) return;
	std::lock_guard lock(injectionMutex);
	pendingReload = std::move(result);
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
			show_info = false;
		}
	}

	ConsumeReload();
	if (isReloading.load()) {
		ImGui::SameLine();
		ImGui::TextUnformatted("Rop.Loading"_lc);
	}
	else if (checkedReload.path == injectionFilePath) {
		if (checkedReload.state == ReloadState::Empty) {
			ImGui::TextWrapped("%s", "Rop.NoEntries"_lc);
		}
		else if (checkedReload.state == ReloadState::Invalid) {
			const auto& error = checkedReload.error;
			const std::string_view expected(error.expected);
			const char* hint = expected == "byte" ? "00-FF" : expected == "size" ? "<= 65536 B" :
				expected == "name" ? "A-Z, a-z, 0-9, _, -" : expected == "address" ? "Rop.Address"_lc : error.expected;
			char line[128], detail[256];
			snprintf(line, sizeof(line), "RopCompiler.DiagLine"_lc, static_cast<int>(error.line));
			snprintf(detail, sizeof(detail), "Rop.Expected"_lc, hint);
			ImGui::PushStyleColor(ImGuiCol_Text, UIHelpers::kColorError);
			ImGui::TextWrapped("%s %s", line, detail);
			ImGui::PopStyleColor();
		}
		else if (checkedReload.state == ReloadState::ReadFailed) {
			ImGui::PushStyleColor(ImGuiCol_Text, UIHelpers::kColorError);
			ImGui::TextWrapped("%s", "Rop.FileFailed"_lc);
			ImGui::PopStyleColor();
		}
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

	if (autoCheckFileChanges)
		AsyncLoadCustomInjections();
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
	// Check the current setting before accepting a completed read for the old path.
	std::string currentFilePath = ThemeManager::Instance().Settings().injectionFilePath;
	if (currentFilePath != injectionFilePath) {
		injectionFilePath = currentFilePath;
		InitCustomInjectionsFile();
		needsReload = true;
	}
	ConsumeReload();
	if (needsReload) AsyncLoadCustomInjections();
	if (!m_emu || !me_mmu || !n_ram_buffer) {
		ImGui::TextDisabled("Injector is unavailable until the emulator RAM is ready.");
		return;
	}
	auto inputbase = m_emu->hardware_id == casioemu::HardwareId::HW_CLASSWIZ_II ? 0x9268 : 0xD180;
	char* base_addr = n_ram_buffer - casioemu::GetRamBaseAddr(m_emu->hardware_id);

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
