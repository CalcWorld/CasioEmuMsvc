#include "CallAnalysis.h"
#include "API/ExecutionTools.hpp"
#include "Hooks.h"
#include "Ui.hpp"
#include "imgui/imgui.h"
#include <Localization.h>

struct CallAnalysis : public UIWindow {
	casioemu::Emulator& emu;
	casioemu::CallRecorder& recorder;
	bool check_caller = false;
	std::string message;
	char caller[260]{};
	uint32_t caller_v{};
	bool check_callee = false;
	char callee[260]{};
	uint32_t callee_v{};
	uint64_t view_epoch{};
	std::vector<casioemu::CallRecorder::Call> viewing_calls;
	CallAnalysis() : UIWindow("Funcs"), emu(*m_emu), recorder(casioemu::DebuggerFor(emu).Recorder()) {}

	void RenderCore() override {
		std::vector<casioemu::CallRecorder::Group> funcs;
		auto status = [&] {
			const std::lock_guard lock(emu.access_mx);
			for (size_t i=0; i<recorder.count({}); ++i) funcs.push_back(recorder.group(i));
			return recorder.status();
		}();
		if (view_epoch != status.epoch) {
			view_epoch = status.epoch;
			viewing_calls.clear();
			message.clear();
		}
		std::sort(funcs.begin(),funcs.end(),[](auto a, auto b){ return a.pc<b.pc; });
		if (message.size()) {
			if (ImGui::Button("CallAnalysis.Close"_lc)) {
				message.clear();
				return;
			}
			ImGui::TextUnformatted(message.c_str());
			return;
		}
		if (status.active) {
			if (ImGui::Button("CallAnalysis.Stop"_lc)) {
				DebugStopCallRecording();
			}
			ImGui::SameLine();
			if (ImGui::Button("CallAnalysis.Clear"_lc)) {
				DebugClearCallRecording();
			}
			ImGui::Separator();
			
			if (funcs.empty()) {
				ImGui::Spacing();
				ImGui::PushStyleColor(ImGuiCol_Text, UIHelpers::kColorMuted);
				ImGui::TextWrapped("Recording... Waiting for function calls to be triggered.");
				ImGui::PopStyleColor();
			}
			else {
				if (ImGui::BeginTable("##records", 2, pretty_table)) {
					ImGui::TableSetupColumn("CallAnalysis.Function"_lc,
						ImGuiTableColumnFlags_WidthStretch, 80);
					ImGui::TableSetupColumn("CallAnalysis.CallCount"_lc,
						ImGuiTableColumnFlags_WidthFixed, 80);
					ImGui::TableHeadersRow();
					for (auto& func : funcs) {
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(lookup_symbol(func.pc, g_labels).c_str());
						ImGui::TableNextColumn();
						ImGui::Text("%d", (int)func.count);
					}
					ImGui::EndTable();
				}
			}
		}
		else {
			if (!viewing_calls.empty()) {
				if (ImGui::Button("CallAnalysis.Close"_lc)) {
					viewing_calls.clear();
					return;
				}
				if (ImGui::BeginTable("##records2", 10, pretty_table)) {
					ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 40);
					ImGui::TableSetupColumn("CallAnalysis.Function"_lc,
						ImGuiTableColumnFlags_WidthFixed, 80);
					ImGui::TableSetupColumn("CallAnalysis.Caller"_lc,
						ImGuiTableColumnFlags_WidthFixed, 80);
					ImGui::TableSetupColumn("R0", ImGuiTableColumnFlags_WidthFixed, 20);
					ImGui::TableSetupColumn("R1", ImGuiTableColumnFlags_WidthFixed, 20);
					ImGui::TableSetupColumn("R2", ImGuiTableColumnFlags_WidthFixed, 20);
					ImGui::TableSetupColumn("R3", ImGuiTableColumnFlags_WidthFixed, 20);
					ImGui::TableSetupColumn(m_emu->chipset.t4x ? "P0" : "ER0", ImGuiTableColumnFlags_WidthFixed, 40);
					ImGui::TableSetupColumn(m_emu->chipset.t4x ? "P2" : "ER2", ImGuiTableColumnFlags_WidthFixed, 40);
					ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1);
					ImGui::TableHeadersRow();
					int i = 0;
					for (auto& func : viewing_calls) {
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::Text("%d", i);
						ImGui::TableNextColumn();
						UIHelpers::ClickableAddress(func.pc);
						ImGui::TableNextColumn();
						UIHelpers::ClickableAddress(func.lr);
						ImGui::TableNextColumn();
						ImGui::Text("%02x", func.xr0 & 0xff);
						ImGui::TableNextColumn();
						ImGui::Text("%02x", (func.xr0 >> 8) & 0xff);
						ImGui::TableNextColumn();
						ImGui::Text("%02x", (func.xr0 >> 16) & 0xff);
						ImGui::TableNextColumn();
						ImGui::Text("%02x", (func.xr0 >> 24) & 0xff);
						ImGui::TableNextColumn();
						ImGui::Text("%04x", m_emu->chipset.t4x ? (func.xr0 & 15) | ((func.xr0 >> 8) & 15) << 4 : func.xr0 & 0xffff);
						ImGui::TableNextColumn();
						ImGui::Text("%04x", m_emu->chipset.t4x ? ((func.xr0 >> 16) & 15) | ((func.xr0 >> 24) & 15) << 4 : (func.xr0 >> 16) & 0xffff);
						ImGui::TableNextColumn();
						ImGui::PushID(i++);
						if (ImGui::Button("CallAnalysis.Stacktrace"_lc)) {
							message = func.stack;
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				return;
			}
			if (ImGui::Button("CallAnalysis.StartRec"_lc)) {
				DebugStartCallRecording(check_caller,caller_v,check_callee,callee_v);
			}
			ImGui::SameLine();
			if (ImGui::Button("CallAnalysis.Clear"_lc)) {
				DebugClearCallRecording();
			}
			ImGui::Separator();
			ImGui::TextUnformatted("CallAnalysis.Filters"_lc);
			ImGui::Checkbox("CallAnalysis.CalleeFilter"_lc,
				&check_callee);
			ImGui::SameLine();
			if (ImGui::InputText("##callee", callee, 260))
				callee_v = strtol(callee, 0, 16);
			ImGui::Checkbox("CallAnalysis.CallerFilter"_lc,
				&check_caller);
			ImGui::SameLine();
			if (ImGui::InputText("##caller", caller, 260))
				caller_v = strtol(caller, 0, 16);
			ImGui::Separator();

			if (funcs.empty()) {
				ImGui::Spacing();
				ImGui::PushStyleColor(ImGuiCol_Text, UIHelpers::kColorMuted);
				ImGui::TextWrapped("Click 'Start Recording' above to begin capturing function calls.");
				ImGui::PopStyleColor();
			}
			else {
				if (ImGui::BeginTable("##records", 2, pretty_table)) {
					ImGui::TableSetupColumn("CallAnalysis.Function"_lc, ImGuiTableColumnFlags_WidthStretch, 80);
					ImGui::TableSetupColumn("CallAnalysis.CallCount"_lc, ImGuiTableColumnFlags_WidthFixed, 80);
					ImGui::TableHeadersRow();
					int i = 0;
					for (auto& func : funcs) {
						ImGui::TableNextRow();
						ImGui::TableNextColumn();

						if (ImGui::Button(lookup_symbol(func.pc, g_labels).c_str())) {
							const std::lock_guard lock(emu.access_mx);
							viewing_calls = recorder.list(func.pc);
						}
						ImGui::TableNextColumn();
						ImGui::Text("%d", (int)func.count);
					}
					ImGui::EndTable();
				}
			}
		}
	}
};

UIWindow* CreateCallAnalysisWindow() { return new CallAnalysis(); }

void DebugStartCallRecording(bool filterCaller,uint32_t caller,bool filterCallee,uint32_t callee) {
	if (!m_emu) return;
	const std::lock_guard lock(m_emu->access_mx);
	casioemu::DebuggerFor(*m_emu).Recorder().start(filterCaller ? std::optional(caller) : std::nullopt,
		filterCallee ? std::optional(callee) : std::nullopt);
}
void DebugStopCallRecording() {
	if (!m_emu) return;
	const std::lock_guard lock(m_emu->access_mx);
	casioemu::DebuggerFor(*m_emu).Recorder().stop();
}
void DebugClearCallRecording() {
	if (!m_emu) return;
	const std::lock_guard lock(m_emu->access_mx);
	casioemu::DebuggerFor(*m_emu).Recorder().clear();
}
std::vector<DebugFunctionCallInfo> DebugGetFunctionCalls(uint32_t function) {
	std::vector<DebugFunctionCallInfo> result;
	if (!m_emu) return result;
	const std::lock_guard lock(m_emu->access_mx);
	const auto& record=casioemu::DebuggerFor(*m_emu).Recorder();
	auto add=[&](uint32_t pc) {
		for (auto& c:record.list(pc)) result.push_back({c.pc,c.lr,c.xr0,std::move(c.stack)});
	};
	if (function) add(function);
	else for (size_t i=0;i<record.count({});++i) add(record.group(i).pc);
	return result;
}
