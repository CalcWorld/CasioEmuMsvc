#include "API/DebugMemory.hpp"
#include "API/ExecutionTools.hpp"
#include "WatchWindow.hpp"
#include "Chipset/CPU.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/ePSCpu.h"
#include "Chipset/T4xCore.hpp"
#include "CodeViewer.hpp"
#include "Config.hpp"
#include "Models.h"
#include "Localization.h"
#include "Peripheral/BatteryBackedRAM.hpp"
#include "Ui.hpp"
#include "imgui/imgui.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <stdlib.h>

void WatchWindow::PrepareRX() {
	const auto view=casioemu::CpuDebugger(*m_emu).snapshot();
	auto val=[&](std::string_view name){return view.value(name);};
	if (m_emu->chipset.epscpu) {
		snprintf(reg_pc,sizeof(reg_pc),"%05x",val("PC"));
		auto show=[&](int i,char* out,size_t size) {
			const auto name=std::to_string(i);
			const auto address=val("INDF"+name);
			snprintf(out,size,val("FSR"+name)&0x80?"%05x":"%02x(SFR)",address);
		};
		show(0,reg_lr,sizeof(reg_lr));
		show(1,reg_ea,sizeof(reg_ea));
		show(2,reg_ex1,sizeof(reg_ex1));
		snprintf(reg_ex2,sizeof(reg_ex2),"%05x",val("LCDAR"));
		snprintf(reg_sp,sizeof(reg_sp),"%04x",val("STKPTR"));
		snprintf(reg_psw,sizeof(reg_psw),"%02x",val("STATUS"));
		snprintf(reg_dsr,sizeof(reg_dsr),"%02x",val("BSR0"));
	} else {
		for(int i=0;i<16;++i) snprintf(reinterpret_cast<char*>(reg_rx[i]),sizeof(reg_rx[i]),"%02x",val("R"+std::to_string(i)));
		snprintf(reg_pc,sizeof(reg_pc),"%05x",(val("CSR")<<16)|val("PC"));
		snprintf(reg_lr,sizeof(reg_lr),"%05x",(val("LCSR")<<16)|val("LR"));
		snprintf(reg_sp,sizeof(reg_sp),"%04x",val("SP"));
		snprintf(reg_ea,sizeof(reg_ea),"%04x",val("EA"));
		snprintf(reg_psw,sizeof(reg_psw),"%02x",val("PSW"));
		snprintf(reg_dsr,sizeof(reg_dsr),"%02x",val("DSR"));
	}
}

void WatchWindow::ShowRX() {
	char id[10];
	if (m_emu->chipset.epscpu) {
	}
	else {
		ImGui::TextColored(~UIHelpers::kColorSuccess, "RXn: ");
		for (int i = 0; i < 16; i++) {
			ImGui::SameLine();
            snprintf(id, sizeof(id), "##data%d", i);
			ImGui::SetNextItemWidth(char_width * 3);
			ImGui::TextUnformatted((char*)&reg_rx[i][0]);
		}
		ImGui::TextUnformatted("ERn: ");
		for (int i = 0; i < 16; i += 2) {
			ImGui::SameLine();
			uint16_t val = uint16_t(strtoul(reinterpret_cast<const char*>(reg_rx[i+1]),nullptr,16)<<8) | uint16_t(strtoul(reinterpret_cast<const char*>(reg_rx[i]),nullptr,16));
			ImGui::Text("%04x ", val);
		}
	}
	auto show_sfr = ([&](char* ptr, const char* label, int i, int width = 4) {
		ImGui::TextColored(~UIHelpers::kColorSuccess, "%s", label);
		ImGui::SameLine();
        snprintf(id, sizeof(id), "##sfr%d", i);
		ImGui::SetNextItemWidth(char_width * width + 5);
		ImGui::TextUnformatted(ptr);
	});
	show_sfr(reg_pc, "PC: ", 1, 6);
	ImGui::SameLine();
	if (m_emu->chipset.epscpu) {
		show_sfr(reg_lr, "INDF0: ", 2, 6);
		ImGui::SameLine();
		show_sfr(reg_ea, "INDF1: ", 3, 6);
		ImGui::SameLine();
		show_sfr(reg_ex1, "INDF2: ", 7, 6);
		ImGui::SameLine();
		show_sfr(reg_sp, "STKPTR: ", 4);
		ImGui::SameLine();
		show_sfr(reg_psw, "STATUS: ", 5, 2);
		ImGui::SameLine();
		show_sfr(reg_dsr, "BSR: ", 6, 2);
		show_sfr(reg_ex2, "LCDAR: ", 8, 6);
	}
	else {
		show_sfr(reg_lr, "LR: ", 2, 6);
		ImGui::SameLine();
		show_sfr(reg_ea, "EA: ", 3);
		ImGui::SameLine();
		show_sfr(reg_sp, "SP: ", 4);
		ImGui::SameLine();
		show_sfr(reg_psw, "PSW: ", 5, 2);
		ImGui::SameLine();
		show_sfr(reg_dsr, "DSR: ", 6, 2);
	}
}
void WatchWindow::ModRX() {
	char id[10];
	if (m_emu->chipset.epscpu) {
		auto edit_sfr = ([&](char* ptr, const char* label, int i, int width) {
			ImGui::TextColored(~UIHelpers::kColorSuccess, "%s", label);
			ImGui::SameLine();
			snprintf(id, sizeof(id), "##epssfr%d", i);
			ImGui::SetNextItemWidth(char_width * width + 5);
			ImGui::InputText(id, ptr, width + 1, ImGuiInputTextFlags_CharsHexadecimal);
		});
		edit_sfr(reg_pc, "PC: ", 1, 6);
		ImGui::SameLine();
		const auto snapshot = m_emu->chipset.epscpu->DebugSnapshot();
		const auto& regs = snapshot.registers;
		const auto show_indirect = [&](const char* label, int id, char* ptr, uint8_t fsr) {
			if (regs[fsr] & 0x80) {
				edit_sfr(ptr, label, id, 6);
				return;
			}
			ImGui::TextColored(~UIHelpers::kColorSuccess, "%s", label);
			ImGui::SameLine();
			ImGui::TextUnformatted(ptr);
		};
		show_indirect("INDF0: ", 2, reg_lr, 0x01);
		ImGui::SameLine();
		show_indirect("INDF1: ", 3, reg_ea, 0x04);
		ImGui::SameLine();
		show_indirect("INDF2: ", 4, reg_ex1, 0x11);
		ImGui::SameLine();
		edit_sfr(reg_sp, "STKPTR: ", 5, 4);
		ImGui::SameLine();
		edit_sfr(reg_psw, "STATUS: ", 6, 2);
		ImGui::SameLine();
		ImGui::TextColored(~UIHelpers::kColorSuccess, "BSR: ");
		ImGui::SameLine();
		ImGui::TextUnformatted(reg_dsr);
		edit_sfr(reg_ex2, "LCDAR: ", 8, 6);
		return;
	}
	ImGui::TextColored(~UIHelpers::kColorSuccess, "RXn: ");
	for (int i = 0; i < 16; i++) {
		ImGui::SameLine();
        snprintf(id, sizeof(id), "##data%d", i);
		ImGui::SetNextItemWidth(char_width * 3);
		ImGui::InputText(id, (char*)&reg_rx[i][0], 3, ImGuiInputTextFlags_CharsHexadecimal);
	}
	// ERn
	// 不可编辑，必须通过Rn编辑
	ImGui::TextUnformatted("ERn: ");
	for (int i = 0; i < 16; i += 2) {
		ImGui::SameLine();
		uint16_t val = uint16_t(strtoul(reinterpret_cast<const char*>(reg_rx[i+1]),nullptr,16)<<8) | uint16_t(strtoul(reinterpret_cast<const char*>(reg_rx[i]),nullptr,16));
		ImGui::Text("%04x ", val);
	}

	auto show_sfr = ([&](char* ptr, const char* label, int i, int width = 4) {
		ImGui::TextColored(~UIHelpers::kColorSuccess, "%s", label);
		ImGui::SameLine();
        snprintf(id, sizeof(id), "##sfr%d", i);
		ImGui::SetNextItemWidth(char_width * width + 2);
		ImGui::InputText(id, (char*)ptr, width + 1, ImGuiInputTextFlags_CharsHexadecimal);
	});
	show_sfr(reg_pc, "PC: ", 1, 6);
	ImGui::SameLine();
	show_sfr(reg_lr, "LR: ", 2, 6);
	ImGui::SameLine();
	show_sfr(reg_ea, "EA: ", 3);
	ImGui::SameLine();
	show_sfr(reg_sp, "SP: ", 4);
	ImGui::SameLine();
	show_sfr(reg_psw, "PSW: ", 5, 2);
	ImGui::SameLine();
	show_sfr(reg_dsr, "DSR: ", 6, 2);
}

void WatchWindow::UpdateRX() {
	const std::lock_guard lock(m_emu->access_mx);
	casioemu::CpuDebugger debug(*m_emu);
	const auto view=debug.snapshot();
	auto write=[&](const std::string& key,const char* text) {
		const auto value=static_cast<uint32_t>(strtoul(text,nullptr,16));
		if (view.value(key)!=value) debug.write(key,value);
	};
	if (m_emu->chipset.epscpu) {
		write("PC",reg_pc);
		write("INDF0",reg_lr);
		write("INDF1",reg_ea);
		write("INDF2",reg_ex1);
		write("STKPTR",reg_sp);
		write("STATUS",reg_psw);
		write("LCDAR",reg_ex2);
		return;
	}
	for(int i=0;i<16;++i) write("R"+std::to_string(i),reinterpret_cast<const char*>(reg_rx[i]));
	const auto pc=static_cast<uint32_t>(strtoul(reg_pc,nullptr,16));
	const auto lr=static_cast<uint32_t>(strtoul(reg_lr,nullptr,16));
	debug.write("PC",pc&0xffff);
	debug.write("CSR",pc>>16);
	debug.write("LR",lr&0xffff);
	debug.write("LCSR",lr>>16);
	write("EA",reg_ea);
	write("SP",reg_sp);
	write("PSW",reg_psw);
}

void WatchWindow::RenderCore() {
	auto& debugger=casioemu::DebuggerFor(*m_emu);
	if (auto* core = m_emu->chipset.t4x) {
		const auto state = core->Snapshot();
		ImGui::Text("T4x PC (word): %04X  SP: %02X", state.pc, ((state.reg[9] & 7) * 16 + (state.reg[8] & 14)) / 2);
		ImGui::Text("Instructions: %llu  Cycles: %llu", static_cast<unsigned long long>(state.instructions), static_cast<unsigned long long>(state.cycles));
		ImGui::Text("%s  Pending: %02X", state.halted ? "HALT" : "RUN", state.pending);
		if (ImGui::Button(m_emu->GetPaused() ? "Continue" : "Pause")) {
			if (m_emu->GetPaused()) debugger.Run(casioemu::DebugRun::Continue); else debugger.Pause();
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!m_emu->GetPaused());
		if (ImGui::Button("Step")) debugger.Run(casioemu::DebugRun::StepInto);
		ImGui::EndDisabled();
		if (ImGui::BeginTable("T4xRegisters", 8, ImGuiTableFlags_Borders)) {
			for (unsigned i = 0; i < 64; ++i) {
				ImGui::TableNextColumn();
				ImGui::Text("R%02u: %X", i, state.reg[i]);
			}
			ImGui::EndTable();
		}
		const auto stop = core->LastDebugStop();
		if (stop.stopped()) ImGui::Text("Debug stop: %u at %04X", unsigned(stop.reason), stop.program_counter);
		if (ImGui::CollapsingHeader("Call stack", ImGuiTreeNodeFlags_DefaultOpen)) {
			const auto frames = casioemu::DebugStack(m_emu->chipset,[](uint32_t){return std::string{};});
			for (const auto& f:frames) {
				UIHelpers::ClickableAddress(f.ProgramCounter,UIHelpers::JumpTarget::Code);
				ImGui::SameLine();
				ImGui::Text("%s return %04X SP %02X",f.IsJump ? "IRQ" : "CALL",f.LinkRegister,f.StackPointer);
			}
		}
		return;
	}
	char_width = ImGui::CalcTextSize("F").x;
	casioemu::Chipset& chipset = m_emu->chipset;
	ImGui::BeginChild("##reg_trace", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * (m_emu->chipset.epscpu ? 11.0f : 8.0f)), false, 0);
	auto rm = m_emu->chipset.run_mode;
	using casioemu::Chipset::RM_HALT;
	using casioemu::Chipset::RM_RUN;
	using casioemu::Chipset::RM_STOP;
	ImGui::TextUnformatted(("WatchWindow.CoreStatus"_l + ": " +
							(rm == RM_RUN ? "Run" : rm == RM_STOP ? "Stop" : rm == RM_HALT ? "Halt" :
							 rm == casioemu::Chipset::RM_DEEP_HALT ? "DEEP-HALT" : "HALT-H"))
			.c_str());
	// ImGui::Text("Psw");
	// for (size_t i = 0; i < 8; i++) {
	//	ImGui::SameLine(i * 25. + 50.);
	//	ImGui::Text("%zu", i);
	// }
	// ImGui::Dummy(ImVec2(0, 0));

	// bool changed = false;
	// for (size_t i = 0; i < 8; i++) {
	//	ImGui::SameLine(i * 25. + 50.);
	//	if (ImGui::Checkbox(("##" + std::to_string(i)).c_str(), &pdx[i])) {
	//		changed = true;
	//	}
	// }

	// if (changed) {
	//	pd = 0;
	//	for (int i = 0; i < 8; i++) {
	//		if (pdx[i]) {
	//			pd |= (1 << i);
	//		}
	//	}
	//	m_emu->ModelDefinition.pd_value = pd;
	// }
	PrepareRX();
	if (chipset.epscpu) {
		const auto debug = chipset.epscpu->DebugSnapshot();
		ImGui::Text("Instructions: %llu  Cycles: %llu",
			static_cast<unsigned long long>(debug.instruction_count),
			static_cast<unsigned long long>(debug.cycle_count));
		auto traceOptions=debugger.TraceSettings();
		int capacity=static_cast<int>(traceOptions.capacity);
		bool active=traceOptions.enabled;
		const bool flip=ImGui::Checkbox("Trace",&active);
		ImGui::SameLine();
		const bool resize=ImGui::InputInt("Capacity",&capacity,256,1024);
		ImGui::SameLine();
		const bool clear=ImGui::Button("Clear trace");
		if (flip || resize || clear)
			debugger.ConfigureTrace(active,static_cast<unsigned>(std::clamp(capacity,0,
				static_cast<int>(casioemu::debug_constraints::traceMaxCapacity))),clear);
	}
	if (!m_emu->GetPaused()) {
		ShowRX();
		if (ImGui::Button("WatchWindow.Pause"_lc)) {
			debugger.Pause();
		}
	}
	else {
		ModRX();
		UpdateRX();
		if (ImGui::Button("WatchWindow.Continue"_lc)) {
			debugger.Run(casioemu::DebugRun::Continue);
		}
	}

	ImGui::EndChild();
	ImGui::Separator();
	static int range = 64;
	ImGui::BeginChild("##stack_trace", ImVec2(0, ImGui::GetWindowHeight() / 2));
	if (ImGui::BeginTable("##Stack_trace", 6, pretty_table)) {
		ImGui::TableSetupColumn("WatchWindow.Function"_lc, ImGuiTableColumnFlags_WidthStretch, 1);
		ImGui::TableSetupColumn("PC", ImGuiTableColumnFlags_WidthFixed, 60);
		ImGui::TableSetupColumn("SP", ImGuiTableColumnFlags_WidthFixed, 40);
		ImGui::TableSetupColumn("ER0", ImGuiTableColumnFlags_WidthFixed, 40);
		ImGui::TableSetupColumn("ER2", ImGuiTableColumnFlags_WidthFixed, 40);
		ImGui::TableSetupColumn("LR", ImGuiTableColumnFlags_WidthStretch, 1);
		ImGui::TableHeadersRow();
		const auto frames=[&] {
			const std::lock_guard lock(m_emu->access_mx);
			return casioemu::DebugStack(chipset,[](uint32_t a){return lookup_symbol(a,g_labels);});
		}();
		if (frames.empty() && !chipset.epscpu) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("No stack frames. Run or step to update stack trace.");
		}
		for (const auto& frame:frames) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn(); ImGui::TextUnformatted(frame.Symbol.c_str());
			ImGui::TableNextColumn(); UIHelpers::ClickableAddress(frame.ProgramCounter);
			ImGui::TableNextColumn(); ImGui::Text("%04X",frame.StackPointer);
			ImGui::TableNextColumn(); ImGui::Text("%04X",frame.Er0);
			ImGui::TableNextColumn(); ImGui::Text("%04X",frame.Er2);
			ImGui::TableNextColumn();
			if (frame.LinkRegisterPushed) {
				if (frame.LinkRegister==0xffffff) ImGui::TextUnformatted("WatchWindow.LrDestroyed"_lc);
				else ImGui::TextUnformatted(lookup_symbol(frame.LinkRegister,g_labels).c_str());
			}
		}
		ImGui::EndTable();
	}
	ImGui::EndChild();
	if (chipset.epscpu && ImGui::CollapsingHeader("EPS6800 Trace Buffer")) {
		const auto trace = chipset.epscpu->TraceBuffer();
		ImGui::BeginChild("##eps_trace_buffer", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 10), true);
		if (ImGui::BeginTable("##eps_trace_table", 7, pretty_table)) {
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("#");
			ImGui::TableSetupColumn("Cycle");
			ImGui::TableSetupColumn("PC");
			ImGui::TableSetupColumn("Opcode");
			ImGui::TableSetupColumn("Next PC");
			ImGui::TableSetupColumn("A");
			ImGui::TableSetupColumn("STATUS");
			ImGui::TableHeadersRow();
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(trace.size()));
			while (clipper.Step()) {
				for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
					const auto& entry = trace[static_cast<size_t>(i)];
					ImGui::TableNextRow();
					ImGui::TableNextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(entry.instruction_count));
					ImGui::TableNextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(entry.cycle_count));
					ImGui::TableNextColumn(); UIHelpers::ClickableAddress(entry.program_counter, UIHelpers::JumpTarget::Code);
					ImGui::TableNextColumn(); ImGui::Text("%08X", entry.instruction);
					ImGui::TableNextColumn(); UIHelpers::ClickableAddress(entry.next_program_counter, UIHelpers::JumpTarget::Code);
					ImGui::TableNextColumn(); ImGui::Text("%02X", entry.accumulator);
					ImGui::TableNextColumn(); ImGui::Text("%02X", entry.status);
				}
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();
	}
	ImGui::BeginChild("##stack_view");
	ImGui::TextUnformatted("WatchWindow.StackMemViewRange"_lc);
	ImGui::SameLine();
	ImGui::SliderInt("##range", &range, 64, 2048);
	uint16_t offset = chipset.epscpu ? 0 : casioemu::CpuDebugger(*m_emu).snapshot().value("SP") & 0xffff;
	mem_editor.ReadFn = [](const ImU8* data, size_t off) -> ImU8 {
		return casioemu::PeekDebugByte(*m_emu,(size_t)data + off);
	};
	mem_editor.WriteFn = [](ImU8* data, size_t off, ImU8 d) {
		casioemu::EditDebugByte(*m_emu,(size_t)data + off,d);
	};
	auto rng = range;
	if (rng + offset >= casioemu::GetRamBaseAddr(m_emu->hardware_id) + casioemu::GetRamSize(m_emu->hardware_id)) {
		rng = casioemu::GetRamSize(m_emu->hardware_id) - offset + casioemu::GetRamBaseAddr(m_emu->hardware_id);
	}
	mem_editor.DrawContents((void*)static_cast<size_t>(offset), rng, offset);
	ImGui::EndChild();
}
