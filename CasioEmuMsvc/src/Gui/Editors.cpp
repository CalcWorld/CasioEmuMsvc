#include "API/DebugMemory.hpp"
#include "Editors.h"
#include "CPU.hpp"
#include "Chipset/Chipset.hpp"
#include "CodeViewer.hpp"
#include "Hooks.h"
#include "Localization.h"
#include "MemBreakPoint.hpp"
#include "Models.h"
#include "Ui.hpp"
#include "hex.hpp"
#include "ePSCpu.h"
#include "Chipset/T4xCore.hpp"

namespace {
	std::vector<MemoryEditor::MarkedSpan> EditorLabels(casioemu::HardwareId hardware) {
		std::vector<MemoryEditor::MarkedSpan> spans;
		for (const auto& region : casioemu::GetCommonMemLabels(hardware)) {
			auto color = (spans.size() % 2) ? ImColor(40,150,40,255) : ImColor(40,40,150,255);
			spans.push_back({region.start, region.length, color, region.desc});
		}
		return spans;
	}

	constexpr uint32_t kEpsFlashBaseWord = 0x18000;
	constexpr size_t kEpsFlashBaseByte = static_cast<size_t>(kEpsFlashBaseWord) * 2;
}

// Write highlights are only UI presentation state. Do not paint them from the
// CPU thread or retain a subscribing window when the debugger is detached.
struct EditorVisualState {
	std::vector<float> heat = std::vector<float>(0x100000);
	std::mutex mutex;
	std::vector<size_t> pending;
	casioemu::DebugConnection writes;
	void Mark(size_t address) {
		if (address >= heat.size()) return;
		const std::lock_guard lock(mutex);
		if (pending.size()<16384) pending.push_back(address);
	}
	void Drain() {
		std::vector<size_t> writes;
		{
			const std::lock_guard lock(mutex);
			writes.swap(pending);
		}
		for (auto address:writes) heat[address]=255;
	}
};

struct HexEditor : public UIWindow, public MemoryEditor {
	void* data{};
	size_t size{};
	size_t display_base{};
	bool mapped = false;
	std::shared_ptr<EditorVisualState> visual;
	bool open_popup = false;
	size_t popup_p = 0;
	HexEditor(const char* name, void* data, size_t size, size_t base) : UIWindow(name), data(data), size(size), display_base(base) {
		flags = ImGuiWindowFlags_NoScrollbar;
		contextmenuuserdata = this;
		ContextMenuFn = [](void* userdata, size_t where) {
			((HexEditor*)userdata)->open_popup = true;
			((HexEditor*)userdata)->popup_p = where;
		};
	}
	void RenderCore() override {
		if (visual) { visual->Drain(); ram_edit_ov=visual->heat.data(); }
		this->DrawContents(data, size, display_base);
		if (open_popup) {
			ImGui::OpenPopup("ContextMenu");
			open_popup = false;
		}
		if (ImGui::BeginPopup("ContextMenu")) {
			UIHelpers::ClickableAddress(popup_p, UIHelpers::JumpTarget::Memory);
			if (ImGui::MenuItem("HexEditors.ContextMenu.MonitorWrite"_lc)) {
				SetMemBp(popup_p, true);
			}
			if (ImGui::MenuItem("HexEditors.ContextMenu.MonitorRead"_lc)) {
				SetMemBp(popup_p, false);
			}
			ImGui::EndPopup();
		}
	}
	void GotoMemoryAddress(uint32_t addr) override {
		if (m_emu->chipset.t4x) addr -= static_cast<uint32_t>(display_base);
		BringToFront();
		GotoAddrAndHighlight(addr, addr + 1);
	}
};
struct SpansHexEditor : public UIWindow, public MemoryEditor {
	void* data{};
	size_t size{};
	size_t display_base{};
	bool mapped = false;
	std::shared_ptr<EditorVisualState> visual;
	std::vector<MarkedSpan> spans{};
	bool open_popup = false;
	size_t popup_p = 0;
	SpansHexEditor(const char* name, void* data, size_t size, size_t base, std::vector<MarkedSpan> spans) : UIWindow(name), data(data), size(size), display_base(base), spans(spans) {
		flags = ImGuiWindowFlags_NoScrollbar;
		contextmenuuserdata = this;
		ContextMenuFn = [](void* userdata, size_t where) {
			((SpansHexEditor*)userdata)->open_popup = true;
			((SpansHexEditor*)userdata)->popup_p = where;
			// ImGui::OpenPopup("ContextMenu");
		};
	}
	void RenderCore() override {
		if (visual) { visual->Drain(); ram_edit_ov=visual->heat.data(); }
		this->DrawContents(data, size, display_base, spans);
		if (open_popup) {
			ImGui::OpenPopup("ContextMenu");
			open_popup = false;
		}
		if (ImGui::BeginPopup("ContextMenu")) {
			UIHelpers::ClickableAddress(popup_p, UIHelpers::JumpTarget::Memory);
			if (ImGui::MenuItem("HexEditors.ContextMenu.MonitorWrite"_lc)) {
				SetMemBp(popup_p, true);
			}
			if (ImGui::MenuItem("HexEditors.ContextMenu.MonitorRead"_lc)) {
				SetMemBp(popup_p, false);
			}
			ImGui::EndPopup();
		}
	}
	void GotoMemoryAddress(uint32_t addr) override {
		BringToFront();
		GotoAddrAndHighlight(addr, addr + 1);
	}
};
inline auto MMU_Hex(auto he) {
	he->mapped=true;
	he->ReadFn = [](const ImU8* data, size_t off) -> ImU8 {
		return casioemu::PeekDebugByte(*m_emu,(size_t)data + off);
	};
	he->WriteFn = [](ImU8* data, size_t off, ImU8 d) {
		casioemu::EditDebugByte(*m_emu,(size_t)data + off,d);
	};
	return he;
}
inline auto Highlight_Default(auto he) {
	he->HighlightFn = [](const ImU8* data, size_t off) -> bool {
		if ((size_t)(data + off) == m_emu->chipset.cpu.reg_sp) {
			return true;
		}
		if (casioemu::HasInputArea(m_emu->hardware_id) &&
			(size_t)(data + off) == casioemu::GetInputAreaOffset(m_emu->hardware_id) + casioemu::PeekDebugByte(*m_emu,casioemu::GetCursorOffset(m_emu->hardware_id))) {
			return true;
		}
		return false;
	};
	return he;
}
inline auto EPS_Code_Hex(auto he, bool flash) {
	// The editor displays the high byte first. The v2 plugin projects the
	// same words low byte first; its byte-addressed ABI is unchanged.
	he->ReadFn = flash ? +[](const ImU8*, size_t off) -> ImU8 {
		const std::lock_guard lock(m_emu->access_mx);
		return casioemu::PeekEpsCodeByte(*m_emu->chipset.epscpu,kEpsFlashBaseByte+off);
	} : +[](const ImU8*, size_t off) -> ImU8 {
		const std::lock_guard lock(m_emu->access_mx);
		return casioemu::PeekEpsCodeByte(*m_emu->chipset.epscpu,off);
	};
	he->WriteFn = flash ? +[](ImU8*, size_t off, ImU8 value) {
		const std::lock_guard lock(m_emu->access_mx);
		if (casioemu::EditEpsCodeByte(m_emu->chipset,kEpsFlashBaseByte+off,value,true))
			m_emu->debugEvents.rom_changed.Emit();
	} : +[](ImU8*, size_t off, ImU8 value) {
		const std::lock_guard lock(m_emu->access_mx);
		if (casioemu::EditEpsCodeByte(m_emu->chipset,off,value,false))
			m_emu->debugEvents.rom_changed.Emit();
	};
	return he;
}
inline auto EPS_VRAM_Hex(auto he) {
	he->ReadFn = [](const ImU8*, size_t off) -> ImU8 {
		const std::lock_guard lock(m_emu->access_mx);
		return m_emu->chipset.epscpu->ReadLcdMemory(off);
	};
	he->WriteFn = [](ImU8*, size_t off, ImU8 value) {
		const std::lock_guard lock(m_emu->access_mx);
		m_emu->chipset.epscpu->WriteLcdMemory(off,value);
	};
	return he;
}

inline auto Image_Hex(HexEditor* he,bool flash) {
	he->data=reinterpret_cast<void*>(static_cast<uintptr_t>(flash));
	he->ReadFn=[](const ImU8* source,size_t at) -> ImU8 {
		const std::lock_guard lock(m_emu->access_mx);
		auto& image=source ? m_emu->chipset.flash_data : m_emu->chipset.rom_data;
		return at<image.size()?image[at]:0xff;
	};
	he->WriteFn=[](ImU8* source,size_t at,ImU8 value) {
		const std::lock_guard lock(m_emu->access_mx);
		auto& image=source ? m_emu->chipset.flash_data : m_emu->chipset.rom_data;
		if (at<image.size() && image[at]!=value) {
			image[at]=value;
			m_emu->debugEvents.rom_changed.Emit();
		}
	};
	return he;
}

std::vector<UIWindow*> GetEditors() {
	std::vector<UIWindow*> windows;
	if (m_emu->chipset.t4x) {
		const char* names[] = {"T4x Registers (nibbles)", "T4x WRAM (nibbles)", "T4x DRAM (bytes)", "T4x ROM (bytes)"};
		const size_t sizes[] = {64, 1024, 4096, m_emu->chipset.rom_data.size()};
		static constexpr size_t bases[] = {0, 0x100, 0x1000, 0};
		for (unsigned space = 0; space < 4; ++space) {
			auto* editor = new HexEditor(names[space], reinterpret_cast<void*>(static_cast<uintptr_t>(space)), sizes[space], bases[space]);
			if (space == 3) editor->ContextMenuFn = nullptr; // ROM has execution breakpoints in CodeViewer.
			editor->ReadFn = [](const ImU8* data, size_t off) -> ImU8 {
				auto* core = m_emu->chipset.t4x;
				unsigned space = static_cast<unsigned>(reinterpret_cast<uintptr_t>(data));
				if (space != 3)
					return core->ReadMemory(space, static_cast<unsigned>(off));
				return core->ReadCodeByte(static_cast<unsigned>(off));
			};
			editor->WriteFn = [](ImU8* data, size_t off, ImU8 value) {
				const unsigned space = static_cast<unsigned>(reinterpret_cast<uintptr_t>(data));
				if (space == 3)
					m_emu->chipset.WriteTiEditorCodeByte(off, value);
				else
					m_emu->chipset.WriteTiEditorMemory(static_cast<unsigned>(bases[space] + off), value);
			};
			windows.push_back(editor);
		}
		return windows;
	}
	if (casioemu::IsEpsFamily(m_emu->hardware_id)) {
		const size_t rom_display_bytes = m_emu->chipset.epscpu->RomFormat() == casioemu::Eps6800RomFormat::UnpackedNibbles
											 ? m_emu->chipset.rom_data.size() / 2
											 : m_emu->chipset.rom_data.size();
		windows.push_back(EPS_Code_Hex(new HexEditor{"Rom", nullptr, rom_display_bytes, 0},false));
		if (!m_emu->chipset.flash_data.empty())
			windows.push_back(EPS_Code_Hex(new HexEditor{"Flash", nullptr, m_emu->chipset.flash_data.size(), kEpsFlashBaseByte},true));
		windows.push_back(MMU_Hex(new HexEditor{"Ram", nullptr, m_emu->chipset.epscpu->DebugLinearMemorySize(), 0}));
		windows.push_back(MMU_Hex(new HexEditor{"Regs", nullptr, 0x80, 0}));
		windows.push_back(EPS_VRAM_Hex(new HexEditor{"VRam", nullptr, m_emu->chipset.epscpu->LcdRawSize(), 0}));
	}
	else {
		windows.push_back(Image_Hex(new HexEditor{"Rom", nullptr, m_emu->chipset.rom_data.size(), 0},false));
		windows.push_back(
			Highlight_Default(
				MMU_Hex(
					new SpansHexEditor{
						"Ram",
						(void*)casioemu::GetRamBaseAddr(m_emu->hardware_id),
						casioemu::GetRamEditorSize(m_emu->hardware_id),
						casioemu::GetRamBaseAddr(m_emu->hardware_id),
						EditorLabels(m_emu->hardware_id)})));
		if (m_emu->hardware_id == casioemu::HW_FX_5800P) {
			windows.push_back(MMU_Hex(new SpansHexEditor{"PRam", (void*)0x40000, 0x8000, 0x40000, EditorLabels(m_emu->hardware_id)}));
			windows.push_back(Image_Hex(new HexEditor{"Flash", nullptr, m_emu->chipset.flash_data.size(), 0},true));
		}
		windows.push_back(MMU_Hex(new HexEditor{"All", 0, 0x100000, 0}));
	}
	auto visual=std::make_shared<EditorVisualState>();
	visual->writes=m_emu->debugEvents.write.Subscribe([weak=std::weak_ptr(visual)]
		(casioemu::MMU&,MemoryEventArgs& event) {
		if (auto state=weak.lock()) state->Mark(event.offset);
	});
	for (auto* window:windows) {
		if (auto* editor=dynamic_cast<HexEditor*>(window); editor&&editor->mapped) editor->visual=visual;
		if (auto* editor=dynamic_cast<SpansHexEditor*>(window); editor&&editor->mapped) editor->visual=visual;
	}
	return windows;
}
