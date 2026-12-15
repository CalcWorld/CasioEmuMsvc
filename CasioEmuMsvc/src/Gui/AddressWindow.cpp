#include "AddressWindow.h"
#include "API/ExecutionTools.hpp"
#include <Localization.h>

class AddressWindow : public UIWindow {
	uint32_t newAddress = 0;
public:
	AddressWindow() : UIWindow("Addrs") {}

	void RenderCore() override {
		auto& tools=casioemu::DebuggerFor(*m_emu);
		using Action=casioemu::DebugWatchAction;
		ImGui::TextUnformatted("AddressWindow.Header"_lc);
		ImGui::Separator();

		if (ImGui::BeginTable("Addresses",3,pretty_table)) {
			ImGui::TableSetupColumn("AddressWindow.Address"_lc);
			ImGui::TableSetupColumn("AddressWindow.Value"_lc);
			ImGui::TableSetupColumn("AddressWindow.Fixed"_lc);
			ImGui::TableHeadersRow();
			for (const auto& watch:tools.Watches()) {
				ImGui::PushID(static_cast<int>(watch.address));
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				UIHelpers::ClickableAddress(watch.address);
				ImGui::TableSetColumnIndex(1);
				uint8_t value=watch.value;
				if (ImGui::InputScalar("##value",ImGuiDataType_U8,&value,0,0,"%x"))
					tools.Watch(watch.address,Action::Write,value);
				ImGui::TableSetColumnIndex(2);
				bool locked=watch.locked;
				if (ImGui::Checkbox("##lock",&locked))
					tools.Watch(watch.address,locked?Action::Freeze:Action::Track,value);
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		ImGui::Separator();
		ImGui::TextUnformatted("AddressWindow.Add"_lc);
		ImGui::InputScalar("Address",ImGuiDataType_U32,&newAddress,0,0,"%x");
		if (ImGui::Button("AddressWindow.AddBtn"_lc)) tools.Watch(newAddress,Action::Add);
	}
};

UIWindow* CreateAddressWindow() { return new AddressWindow(); }

std::vector<DebugAddressLockInfo> DebugGetAddressLocks() {
	std::vector<DebugAddressLockInfo> result;
	if (m_emu) for (const auto& w:casioemu::DebuggerFor(*m_emu).Watches()) result.push_back({w.address,w.value,w.locked});
	return result;
}

void DebugSetAddressLock(uint32_t address,uint8_t value,bool locked) {
	if (!m_emu) return;
	auto& tools=casioemu::DebuggerFor(*m_emu);
	using Action=casioemu::DebugWatchAction;
	if (tools.Watch(address,locked?Action::Freeze:Action::Track,value) && !locked)
		tools.Watch(address,Action::Write,value);
}

bool DebugRemoveAddressLock(uint32_t address) {
	return m_emu && casioemu::DebuggerFor(*m_emu).Watch(address,casioemu::DebugWatchAction::Delete);
}
void DebugClearAddressLocks() {
	if (m_emu) casioemu::DebuggerFor(*m_emu).ClearWatches();
}
