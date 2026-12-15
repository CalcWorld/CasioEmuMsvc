#include "VariableWindow.h"
#include "API/DebugVariables.hpp"
#include "Models.h"
#include "Localization.h"
#include "Ui.hpp"
#include "imgui/imgui.h"
#include <string>
void VariableWindow::RenderCore() {
	auto table = casioemu::ReadDebugVariables(*m_emu);
	if (table.rows.empty()) {
		ImGui::TextUnformatted("No known variable map for this hardware.");
		return;
	}

	static bool showaddr = false;
	static bool showhex = false;
	static bool showimg_auto = true;
	static bool showimg_f = false;
	const bool s_im = showimg_f || (showimg_auto && table.complex);

	int cols = 2;
	if (s_im) cols++;
	if (showhex) cols += (s_im ? 2 : 1);
	if (showaddr) cols += (s_im ? 2 : 1);

	if (ImGui::BeginTable("##vars_table", cols, pretty_table)) {
		ImGui::TableSetupColumn("VarWindow.Variable"_lc, ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn("VarWindow.ReP"_lc, ImGuiTableColumnFlags_WidthStretch, 2.0f);
		if (s_im) {
			ImGui::TableSetupColumn("VarWindow.ImP"_lc, ImGuiTableColumnFlags_WidthStretch, 2.0f);
		}
		if (showhex) {
			ImGui::TableSetupColumn("Real Hex", ImGuiTableColumnFlags_WidthStretch, 1.5f);
			if (s_im) {
				ImGui::TableSetupColumn("Imag Hex", ImGuiTableColumnFlags_WidthStretch, 1.5f);
			}
		}
		if (showaddr) {
			ImGui::TableSetupColumn("Real Addr", ImGuiTableColumnFlags_WidthStretch, 1.2f);
			if (s_im) {
				ImGui::TableSetupColumn("Imag Addr", ImGuiTableColumnFlags_WidthStretch, 1.2f);
			}
		}
		ImGui::TableHeadersRow();

		for (const auto& v : table.rows) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(v.name);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(v.real.value.c_str());
			if (s_im) {
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(v.imaginary ? v.imaginary->value.c_str() : "");
			}
			if (showhex) {
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(v.real.hex.c_str());
				if (s_im) {
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(v.imaginary ? v.imaginary->hex.c_str() : "");
				}
			}
			if (showaddr) {
				ImGui::TableNextColumn();
				UIHelpers::ClickableAddress(v.real.address);
				if (s_im) {
					ImGui::TableNextColumn();
					if (v.imaginary) UIHelpers::ClickableAddress(v.imaginary->address);
				}
			}
		}

		ImGui::EndTable();
	}

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	ImGui::Checkbox("VarWindow.ShowAddrOpt"_lc, &showaddr);
	ImGui::SameLine();
	ImGui::Checkbox("VarWindow.ShowHexOpt"_lc, &showhex);
	ImGui::SameLine();
	ImGui::Checkbox("VarWindow.ShowImPWhenComplex"_lc, &showimg_auto);
	ImGui::SameLine();
	ImGui::Checkbox("VarWindow.AlwaysShowImP"_lc, &showimg_f);
}
