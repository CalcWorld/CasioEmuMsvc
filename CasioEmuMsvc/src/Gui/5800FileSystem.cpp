#include "API/DebugMemory.hpp"
#include "Core/Directory5800.hpp"
#include "BatteryBackedRAM.hpp"
#include "Chipset.hpp"
#include "Ui.hpp"
#include "Localization.h"
class Fx5800FileSystem : public UIWindow {
public:
	Fx5800FileSystem() : UIWindow("Files") {
	}
	std::vector<std::string> pathes;
	uint32_t curptr = 0;
	std::vector<casioemu::Fx5800FileEntry> Dir() {
		const std::lock_guard lock(m_emu->access_mx);
		auto peek = [](uint32_t a) { return casioemu::PeekDebugByte(m_emu->chipset,a); };
		auto dir = casioemu::ReadFx5800Directory(0,0,peek);
		for (const auto& name : pathes) {
			if (!dir) return {};
			auto found = std::find_if(dir->entries.begin(),dir->entries.end(),[&](const auto& e) {
				return e.folder && e.valid && e.name == name;
			});
			if (found == dir->entries.end()) return {};
			dir = casioemu::ReadFx5800Directory(found->address,found->count,peek);
		}
		if (!dir) return {};
		curptr = dir->address;
		return std::move(dir->entries);
	}
	// 通过 UIWindow 继承
	void RenderCore() override {
		std::string fin = "/";
		for (auto& path : pathes) {
			fin += path;
			fin += "/";
		}
		if (fin.size() > 1) {
			fin.resize(fin.size() - 1);
		}
		if (ImGui::Button("5800FS.Back"_lc)) {
			if (pathes.size())
				pathes.resize(pathes.size() - 1);
		}
		ImGui::SameLine();
		ImGui::TextUnformatted(fin.c_str());
		ImGui::Text("%06X", curptr);
		if (ImGui::BeginTable("", 2, pretty_table)) {
			ImGui::TableSetupColumn("5800FS.Name"_lc, ImGuiTableColumnFlags_WidthStretch, 1);
			ImGui::TableSetupColumn("5800FS.Length"_lc, ImGuiTableColumnFlags_WidthFixed, 80);
			ImGui::TableHeadersRow();
			auto d = Dir();
			for (auto& a : d) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (a.folder) {
					ImGui::PushID(a.address);
					if (ImGui::Selectable(a.name.c_str(), false,
						a.valid ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled)) {
						pathes.push_back(a.name);
					}
					ImGui::PopID();
				}
				else {
					if (ImGui::Selectable(a.name.c_str(), false,
						a.valid ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled)) {
                    char buf[40]{};
                    snprintf(buf, sizeof(buf), "%06X", a.address);
                    ImGui::SetClipboardText(buf);
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%06X", a.address);
				}
				ImGui::TableNextColumn();
				ImGui::Text("%d", a.count);
			}
			ImGui::EndTable();
		}
	}
};
UIWindow* CreateFx5800FileSystem() {
	return new Fx5800FileSystem();
}