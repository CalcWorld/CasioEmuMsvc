#include "MemBreakPoint.hpp"
#include "API/ExecutionTools.hpp"
#include "Chipset/CPU.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/ePSCpu.h"
#include "Chipset/T4xCore.hpp"
#include "Emulator.hpp"
#include "Gui/Hooks.h"
#include "Ui.hpp"
#include "imgui/imgui.h"
#include <Localization.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <stdlib.h>

void Breakpoints::DrawContent() {
	if (break_point_hash.empty()) {
		ImGui::PushStyleColor(ImGuiCol_Text, UIHelpers::kColorMuted);
		ImGui::TextWrapped("No memory breakpoints set. Enter an address in hex and click 'Add' below to monitor memory access.");
		ImGui::PopStyleColor();
		return;
	}
	ImGuiListClipper c;
	static int selected = -1;
	c.Begin(break_point_hash.size());
	char buf[12] = {0};
	while (c.Step()) {

		for (int i = c.DisplayStart; i < c.DisplayEnd; i++) {
			MemBPData_t& data = break_point_hash[i];
			snprintf(buf, sizeof(buf), "%lx", (unsigned long)data.addr);
			ImGui::PushID(i);
			if (ImGui::Selectable(buf, selected == i)) {
				selected = i;
			}
			ImGui::PopID();
			if (ImGui::BeginPopupContextItem()) {
				selected = i;

				ImGui::TextUnformatted("MemBP.BPType"_lc);
				if (ImGui::Button("HexEditors.ContextMenu.MonitorRead"_lc)) {
					target_addr = i;
					data.enableWrite = 0;
					data.records.clear();
					SyncCoreBreakpoints();
					ImGui::CloseCurrentPopup();
				}
				if (ImGui::Button("HexEditors.ContextMenu.MonitorWrite"_lc)) {
					data.enableWrite = true;
					target_addr = i;
					data.records.clear();
					SyncCoreBreakpoints();
					ImGui::CloseCurrentPopup();
				}
				if (m_emu && (m_emu->chipset.epscpu || m_emu->chipset.t4x)) {
					bool configuration_changed = false;
					configuration_changed |= ImGui::Checkbox("Enabled", &data.enabled);
					configuration_changed |= ImGui::Checkbox("Compare data", &data.compareData);
					if (data.compareData) {
						int compare_data = data.data;
						int compare_mask = data.mask;
						if (ImGui::InputInt("Data", &compare_data, 1, 16, ImGuiInputTextFlags_CharsHexadecimal)) {
							data.data = static_cast<uint8_t>(compare_data);
							configuration_changed = true;
						}
						if (ImGui::InputInt("Mask", &compare_mask, 1, 16, ImGuiInputTextFlags_CharsHexadecimal)) {
							data.mask = static_cast<uint8_t>(compare_mask);
							configuration_changed = true;
						}
					}
					{
						int skip_count = static_cast<int>(std::min<uint64_t>(data.skipCount, 0x7fffffffu));
						if (ImGui::InputInt("Skip count", &skip_count, 1, 10)) {
							data.skipCount = static_cast<uint64_t>(std::max(skip_count, 0));
							configuration_changed = true;
						}
					}
					if (configuration_changed)
						SyncCoreBreakpoints();
				}
				ImGui::Separator();
				if (ImGui::Button("MemBP.Delete"_lc)) {
					data.records.clear();
					if (target_addr == i) {
						target_addr = -1;
					}
					break_point_hash.erase(break_point_hash.begin() + i);
					SyncCoreBreakpoints();
					ImGui::CloseCurrentPopup();
				}
				ImGui::EndPopup();
			}
		}
	}
}

void Breakpoints::DrawFindContent() {
	if (target_addr == -1) {
		ImGui::TextColored(~UIHelpers::kColorWarning, "%s", "MemBP.NoBPHint"_lc);
		return;
	}
	int write = break_point_hash[target_addr].enableWrite;
	static ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersV | ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable;
	ImGui::Text("MemBP.MonitoringHint"_lc,
		break_point_hash[target_addr].addr);
	ImGui::SameLine();
	static const char* fx = "";
	if (ImGui::Button("MemBP.ClearRec"_lc)) {
		casioemu::DebuggerFor(*m_emu).ClearHits(break_point_hash[target_addr].addr,write != 0);
	}
	if (ImGui::BeginTable("##outputtable", 2, flags)) {
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("MemBP.ColPC"_lc);
		ImGui::TableSetupColumn("");
		ImGui::TableHeadersRow();
		int i = 0;
		auto& tools=casioemu::DebuggerFor(*m_emu);
		const auto address=break_point_hash[target_addr].addr;
		if (!tools.IsNx()) {
			auto hits=tools.CoreHits(address,write!=0);
			for (const auto& hit : hits) {
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				UIHelpers::ClickableAddress(hit.program_counter, UIHelpers::JumpTarget::Code);
				ImGui::TableSetColumnIndex(1);
				ImGui::Text("%s %02X", hit.write ? "W" : "R", hit.value);
			}
		}
		for (const auto& kv : ExternalListHits(address,write!=0)) {
			uint32_t pc_addr = kv.first;
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			// Clickable address → left-click navigates CodeViewer; right-click offers memory jump
			UIHelpers::ClickableAddress(pc_addr, UIHelpers::JumpTarget::Code);
			ImGui::TableSetColumnIndex(1);
			ImGui::PushID(i++);
			if (ImGui::Button("MemBP.ViewCallstack"_lc)) {
				fx = kv.second.stacktrace.c_str();
				SDL_ShowSimpleMessageBox(0, "", fx, 0);
			}
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}


void Breakpoints::UpdateRegisterBreakpointConfig() {
	casioemu::DebuggerFor(*m_emu).CompareStack(break_on_sp ? static_cast<uint8_t>(reg_compare_mode) : 0,target_sp);
}

void Breakpoints::RenderCore() {
	std::lock_guard lock(breakpoints_mutex);
	if (m_emu) {
		const auto version=casioemu::DebuggerFor(*m_emu).MemoryVersion();
		if (version!=last_core_breakpoint_version) {
			RefreshCoreBreakpoints();
			last_core_breakpoint_version=version;
		}
	}
	if (ImGui::BeginTabBar("Breakpoints")) {
		if (ImGui::BeginTabItem("Memory")) {
			static char buf[10] = {0};
			ImGui::BeginChild("##srcollingmbp", ImVec2(0, break_on_cv ? ImGui::GetWindowHeight() - ImGui::GetTextLineHeightWithSpacing() * 6 : ImGui::GetWindowHeight() / 3));
			DrawContent();
			ImGui::EndChild();
			ImGui::SetNextItemWidth(ImGui::CalcTextSize("F").x * 8);
			ImGui::InputText(
				"##addressin",
				buf, 10, ImGuiInputTextFlags_CharsHexadecimal);
			ImGui::SameLine();
			if (ImGui::Button("MemBP.AddAddr"_lc)) {
				break_point_hash.push_back({.addr = (uint32_t)strtol(buf, nullptr, 16)});
				SyncCoreBreakpoints();
			}
			ImGui::Checkbox("MemBP.BreakWhenHit"_lc,
				&break_on_cv);
			if (target_addr >= 0 && static_cast<size_t>(target_addr) < break_point_hash.size() &&
				break_point_hash[target_addr].breakWhenHit != break_on_cv) {
				break_point_hash[target_addr].breakWhenHit = break_on_cv;
				SyncCoreBreakpoints();
			}
			if (!break_on_cv) {
				ImGui::BeginChild("##findoutput");
				DrawFindContent();
				ImGui::EndChild();
			}
			ImGui::EndTabItem();
		}
		if (!m_emu->chipset.t4x && ImGui::BeginTabItem("Register")) {
			const bool eps6800 = m_emu && m_emu->chipset.epscpu;
			static char buf[10] = {0};
			ImGui::Combo("BP.RegCmpMode"_lc, &reg_compare_mode, "Disabled\0Equal\0Not Equal\0Greater\0Less\0Greater or Equal\0Less or Equal\0");
			if (eps6800)
				ImGui::TextDisabled("EPS6800 STKPTR (00-1F)");
			ImGui::Separator();
			ImGui::SetNextItemWidth(ImGui::CalcTextSize("F").x * 8);
			if (ImGui::InputText(
					"##addressin2",
					buf, 10, ImGuiInputTextFlags_CharsHexadecimal)) {
				target_sp = (uint16_t)strtol(buf, nullptr, 16);
				if (eps6800)
					target_sp &= 0x1f;
			}
			ImGui::SameLine();
			ImGui::Checkbox(eps6800 ? "STKPTR" : "BP.SPHint"_lc, &break_on_sp);
			UpdateRegisterBreakpointConfig();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
}

void Breakpoints::RefreshCoreBreakpoints() {
	if (!m_emu)
		return;
	/* Track the selected breakpoint by (address, write) instead of by index so
	 * a core reorder or length change cannot silently retarget the checkbox. */
	bool have_selected = target_addr >= 0 && static_cast<size_t>(target_addr) < break_point_hash.size();
	const uint32_t selected_addr = have_selected ? break_point_hash[target_addr].addr : 0;
	const bool selected_write = have_selected ? break_point_hash[target_addr].enableWrite : false;
	const auto core_breakpoints = casioemu::DebuggerFor(*m_emu).MemoryPoints();
	std::vector<MemBPData_t> refreshed;
	refreshed.reserve(core_breakpoints.size());
	for (const auto& item : core_breakpoints) {
		refreshed.push_back({
			.enableWrite = item.write,
			.breakWhenHit = item.break_when_hit,
			.enabled = item.enabled,
			.compareData = item.compare_data,
			.data = item.data,
			.mask = item.mask,
			.skipCount = item.skip_count,
			.addr = item.address});
	}
	break_point_hash = std::move(refreshed);
	if (have_selected) {
		const auto it = std::find_if(break_point_hash.begin(), break_point_hash.end(), [&](const MemBPData_t& bp) {
			return bp.addr == selected_addr && bp.enableWrite == selected_write;
		});
		if (it != break_point_hash.end()) {
			target_addr = static_cast<int>(std::distance(break_point_hash.begin(), it));
			break_on_cv = it->breakWhenHit;
			return;
		}
	}
	target_addr = -1;
	break_on_cv = false;
}

void Breakpoints::ExternalAddBp(uint32_t addr, bool write) {
	ExternalAddBp(addr, write, false);
}

void Breakpoints::ExternalAddBp(uint32_t addr, bool write, bool breakWhenHit,
	bool enabled, bool compareData, uint8_t data, uint8_t mask, uint64_t skipCount) {
	std::lock_guard lock(breakpoints_mutex);
	break_point_hash.push_back({.enableWrite = write, .breakWhenHit = breakWhenHit,
		.enabled = enabled, .compareData = compareData, .data = data, .mask = mask,
		.skipCount = skipCount, .addr = addr});
	target_addr = break_point_hash.size() - 1;
	break_on_cv = breakWhenHit;
	SyncCoreBreakpoints();
}

bool Breakpoints::ExternalRemoveBp(uint32_t addr, bool write) {
	std::lock_guard lock(breakpoints_mutex);
	auto it = std::find_if(break_point_hash.begin(), break_point_hash.end(), [&](const MemBPData_t& bp) {
		return bp.addr == addr && bp.enableWrite == write;
	});
	if (it == break_point_hash.end())
		return false;
	const auto removed = static_cast<int>(std::distance(break_point_hash.begin(), it));
	break_point_hash.erase(it);
	if (target_addr == removed)
		target_addr = -1;
	else if (target_addr > removed)
		--target_addr;
	SyncCoreBreakpoints();
	return true;
}

void Breakpoints::ExternalClearBps() {
	std::lock_guard lock(breakpoints_mutex);
	break_point_hash.clear();
	target_addr = -1;
	break_on_cv = false;
	SyncCoreBreakpoints();
}

void Breakpoints::SyncCoreBreakpoints() {
	if (!m_emu) return;
	auto& tools=casioemu::DebuggerFor(*m_emu);
	const auto old=tools.MemoryPoints();
	for (const auto& item:break_point_hash)
		tools.Configure(casioemu::MemoryBreakpoint{item.addr,item.enableWrite,item.enabled,item.breakWhenHit,
			item.compareData,item.data,item.mask,item.skipCount});
	for (const auto& bp:old) {
		const auto it=std::find_if(break_point_hash.begin(),break_point_hash.end(),[&](const auto& row) {
			return row.addr==bp.address && row.enableWrite==bp.write;
		});
		if (it==break_point_hash.end()) tools.RemoveMemory(bp.address,bp.write);
	}
}

std::vector<MemBPData_t> Breakpoints::ExternalListBps() const {
	std::lock_guard lock(breakpoints_mutex);
	return break_point_hash;
}

std::vector<std::pair<uint32_t, Record>> Breakpoints::ExternalListHits(uint32_t addr, bool write) const {
	// Legacy pane displays the most recent record for each instruction address.
	std::map<uint32_t,Record> by_pc;
	for (const auto& hit:casioemu::DebuggerFor(*m_emu).NxHits(addr,write)) {
		if (by_pc.contains(hit.pc)) continue;
		Record record{hit.stack,hit.lr,{}};
		for (const auto& reg:hit.registers) record.registers[reg.name]=reg.value;
		by_pc.emplace(hit.pc,std::move(record));
	}
	return {by_pc.begin(),by_pc.end()};
}

void SetMemBp(uint32_t addr,bool write) {
	if (m_emu) casioemu::DebuggerFor(*m_emu).Configure(casioemu::MemoryBreakpoint{addr,write,true,false});
}
