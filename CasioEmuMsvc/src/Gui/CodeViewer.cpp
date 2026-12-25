#include "CodeViewer.hpp"
#include "API/Disassembly.hpp"
#include "API/ExecutionTools.hpp"
#include "API/DebugStack.hpp"
#include "Chipset/CPU.hpp"
#include "Chipset/Chipset.hpp"
#include "Config.hpp"
#include "Emulator.hpp"
#include "FileDialog.hpp"
#include "Hooks.h"
#include "Logger.hpp"
#include "SysDialog.h"
#include "U8Disas.h"
#include "ePSCpu.h"
#include "Chipset/T4xCore.hpp"
#ifdef CASIOEMU_CORE_WEB
#include "WebDebuggerGui.h"
#endif
#include "imgui/imgui.h"
#include <Localization.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ePSDisas.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iostream>
#include <ostream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>
casioemu::Emulator* m_emu = nullptr;

uint32_t pc_cache = 0;

static bool IsRegister(std::string_view s) {
	// Casio fx-9860G (nX-U8/100) 的常见寄存器列表
	static const char* const regs[] = {
		"R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15",
		"ER0", "ER2", "ER4", "ER6", "ER8", "ER10", "ER12", "ER14",
		"XR0", "XR4", "XR8", "XR12",
		"QR0", "QR8",
		"CR0", "CR1", "CR2", "CR3", "CR4", "CR5", "CR6", "CR7", "CR8", "CR9", "CR10", "CR11", "CR12", "CR13", "CR14", "CR15",
		"CER0", "CER2", "CER4", "CER6", "CER8", "CER10", "CER12", "CER14",
		"CXR0", "CXR4", "CXR8", "CXR12",
		"CQR0", "CQR8",
		"SP", "EA", "PC", "PSW", "EPSW", "ECSR", "ELR", "LR"};
	for (const char* r : regs) {
		if (s == r)
			return true;
	}
	return false;
}

static bool IsImmediate(std::string_view word) {
	if (word.empty())
		return false;
	// 如果是以数字、$开头，或者是形如 -5 的负数，则认定为立即数或地址
	if (std::isdigit(word[0]) || word[0] == '$')
		return true;
	if (word.length() > 1 && word[0] == '-' && (std::isdigit(word[1]) || (word[1] >= 'A' && word[1] <= 'F')))
		return true;

	// 如果全部为 16 进制字符 (U8Disas 格式化出来的通常是大写 A-F)
	for (char c : word) {
		if (!std::isxdigit(c))
			return false;
	}
	return true;
}

static void RenderSyntaxHighlight(const CodeElem& row) {
	if (row.is_label) {
		// 标号整体着色为高亮黄
		ImGui::TextColored(~ImVec4(1.0f, 1.0f, 0.4f, 1.0f), "%s", row.srcbuf);
		return;
	}

	const auto sv = row.DisplayText();
	if (sv.empty()) {
		ImGui::TextUnformatted("");
		return;
	}

	// 定义语法高亮的主题颜色
	ImVec4 col_hex = ~ImVec4(0.5f, 0.5f, 0.5f, 1.0f);	// 机器码：灰色
	ImVec4 col_mnem = ~ImVec4(0.3f, 0.8f, 1.0f, 1.0f);	// 助记符：亮蓝
	ImVec4 col_reg = ~ImVec4(1.0f, 0.6f, 0.6f, 1.0f);	// 寄存器：粉红
	ImVec4 col_imm = ~ImVec4(0.6f, 1.0f, 0.6f, 1.0f);	// 立即数：亮绿
	ImVec4 col_punct = ~ImVec4(0.8f, 0.8f, 0.8f, 1.0f); // 标点符：浅灰
	ImVec4 col_def = ~ImVec4(0.9f, 0.9f, 0.9f, 1.0f);	// 默认符：白色

	struct Token {
		ImVec4 color;
		std::string_view text;
	};
	std::vector<Token> tokens;

	if (row.instructionOffset)
		tokens.push_back({col_hex, std::string_view(row.srcbuf, row.instructionOffset)});

	bool first_word = true;
	size_t i = 0;
	while (i < sv.length()) {
		if (std::isspace(sv[i])) {
			size_t start = i;
			while (i < sv.length() && std::isspace(sv[i]))
				i++;
			tokens.push_back({col_def, sv.substr(start, i - start)});
		}
		else if (std::isalpha(sv[i]) || sv[i] == '$' || sv[i] == '-' || std::isdigit(sv[i]) || sv[i] == '_' || sv[i] == '.') {
			// 提取词语
			size_t start = i;
			while (i < sv.length() && (std::isalnum(sv[i]) || sv[i] == '$' || sv[i] == '_' || sv[i] == '-' || sv[i] == '.'))
				i++;
			std::string_view word = sv.substr(start, i - start);

			ImVec4 color = col_def;
			if (first_word && std::isalpha(word[0])) { // 第一段非空字母视作指令助记符
				color = col_mnem;
				first_word = false;
			}
			else if (IsRegister(word)) {
				color = col_reg;
			}
			else if (IsImmediate(word)) {
				color = col_imm;
			}
			tokens.push_back({color, word});
		}
		else {
			// 提取标点符号 (比如 , [ ] + :)
			size_t start = i;
			while (i < sv.length() && !std::isalnum(sv[i]) && !std::isspace(sv[i]) && sv[i] != '$' && sv[i] != '-' && sv[i] != '_' && sv[i] != '.')
				i++;
			tokens.push_back({col_punct, sv.substr(start, i - start)});
		}
	}

	// 一次性紧凑渲染所有 Token
	for (size_t t = 0; t < tokens.size(); t++) {
		ImGui::TextColored(tokens[t].color, "%.*s", (int)tokens[t].text.length(), tokens[t].text.data());
		if (t + 1 < tokens.size()) {
			ImGui::SameLine(0, 0); // 并行绘制，消除元素间隙
		}
	}
}

CodeElem CodeViewer::LookUp(uint32_t offset, int* idx) {
	if (codes.empty()) {
		if (idx)
			*idx = 0;
		return {};
	}
	auto it = std::find_if(
		codes.begin(), codes.end(), [&](const CodeElem& a) {
			return a.offset == offset && !a.is_label;
		});
	if (it == codes.end()) {
		it = codes.begin();
	}
	if (idx)
		*idx = it - codes.begin();
	return {.offset = it->offset};
}
CodeViewer::~CodeViewer() {
	debugConnections.clear();
}

void CodeViewer::SetupHooks() {
	auto invalidate=[this] { disasmRevision.fetch_add(1,std::memory_order_release); };
	debugConnections.push_back(m_emu->debugEvents.rom_changed.Subscribe(invalidate));
	debugConnections.push_back(m_emu->debugEvents.state_restored.Subscribe(invalidate));
}

void SetDebugbreak() {
	if (m_emu) casioemu::DebuggerFor(*m_emu).Pause();
	if (code_viewer) code_viewer->ExternalBP();
}

void CodeViewer::ExternalBP() { externalFocus.store(true,std::memory_order_release); }

void CodeViewer::PrepareDisasm() {
	const auto rev=disasmRevision.load(std::memory_order_acquire);
	if (disasmJob.valid() || requestedRevision==rev) return;
	auto source=[&] {
		const std::lock_guard lock(m_emu->access_mx);
		return casioemu::Disassembly::Capture(m_emu->chipset);
	}();
	const auto labels=g_labels;
	requestedRevision=rev;
	disasmJob=std::async(std::launch::async,[source=std::move(source),labels] {
		using Architecture=casioemu::Disassembly::Architecture;
		casioemu::Disassembly model(source);
		if (source.arch!=Architecture::T4x)
			for(const auto& label:labels) model.symbols[label.address]=label.name;
		std::vector<CodeElem> result;
		result.reserve(model.lines.size()+model.symbols.size());
		for (const auto& l:model.lines) {
			auto label=model.symbols.find(l.pc);
			if (label!=model.symbols.end()) {
				CodeElem row{};
				row.offset=l.pc;
				row.is_label=true;
				std::snprintf(row.srcbuf,sizeof(row.srcbuf),"%s:",label->second.c_str());
				result.push_back(row);
			}
			CodeElem row{};
			row.offset=l.pc;
			row.xref_operand=l.target;
			const int prefix = source.arch==Architecture::T4x
				? std::snprintf(row.srcbuf,sizeof(row.srcbuf),"%04X  %-4s   ",l.pc,l.bytes.c_str())
				: std::snprintf(row.srcbuf,sizeof(row.srcbuf),"%-13s",l.bytes.c_str());
			row.instructionOffset = static_cast<uint8_t>(std::clamp(prefix,0,int(sizeof(row.srcbuf)-1)));
			std::snprintf(row.srcbuf+row.instructionOffset,sizeof(row.srcbuf)-row.instructionOffset,"%s",l.text.c_str());
			if (l.target>=0) {
				auto shown=model.present(l);
				if (shown!=l.text) row.presentation=std::move(shown);
			}
			result.push_back(std::move(row));
		}
		return result;
	});
}

void CodeViewer::PollDisasm() {
	if (!disasmJob.valid() || disasmJob.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
	try {
		auto next=disasmJob.get();
		if (requestedRevision!=disasmRevision.load(std::memory_order_acquire)) return;
		const std::lock_guard lock(codesMutex);
		codes=std::move(next);
		max_row=static_cast<int>(codes.size());
		first_col=cur_col=0;
		last_found_idx=-1;
		readyRevision=requestedRevision;
	} catch(const std::exception& e) {
		casioemu::logger::Warn("Debugger","Disassembly failed: %s",e.what());
		readyRevision=requestedRevision;
	}
}

void CodeViewer::DrawContent() {
	ImGuiListClipper c;
	c.Begin(max_row, ImGui::GetTextLineHeightWithSpacing());
	hovered_line = -1;
	while (c.Step()) {
		first_col = c.DisplayStart;
		for (int line_i = c.DisplayStart; line_i < c.DisplayEnd; line_i++) {
			const auto& e = codes[line_i];
			auto it = visibleBreakpoints.find(e.offset);
			auto bb = it == visibleBreakpoints.end();
			if (!e.is_label) {
				if (e.offset == pc_cache) {
					ImGui::TextColored(~ImVec4(0.0, 1.0, 0.0, 1.0), " > ");
				}
				else {
					if (bb) {
						ImGui::Text("   ");
						if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)) {
							AddBreakpoint(e.offset);
						}
					}
					else {
						if (it != visibleBreakpoints.end()) {
							ImGui::TextColored(~ImVec4(1.0, 0.0, 0.0, 1.0), " x ");
							if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)) {
								RemoveBreakpoint(e.offset);
							}
							{
								const std::string popup_id = "##eps_exec_bp_" + std::to_string(line_i);
								if (ImGui::BeginPopupContextItem(popup_id.c_str())) {
									auto details = casioemu::DebuggerFor(*m_emu).ExecutionPoints();
									auto detail = std::find_if(details.begin(), details.end(), [&](const auto& item) {
										return item.address == e.offset;
									});
									if (detail != details.end()) {
										bool changed = ImGui::Checkbox("Enabled", &detail->enabled);
										int skip_count = static_cast<int>(std::min<uint64_t>(detail->skip_count, 0x7fffffffu));
										if (ImGui::InputInt("Skip count", &skip_count, 1, 10)) {
											detail->skip_count = static_cast<uint64_t>(std::max(skip_count, 0));
											changed = true;
										}
										ImGui::Text("Hit count: %llu", static_cast<unsigned long long>(detail->hit_count));
										if (changed) {
											casioemu::DebuggerFor(*m_emu).Configure(*detail);
										}
									}
									ImGui::EndPopup();
								}
							}
						}
					}
				}
				ImGui::SameLine();
				ImGui::TextColored(~ImVec4(1.0, 1.0, 0.0, 1.0), "%05x", e.offset);
				ImGui::SameLine();
			}
			ImGui::PushID(line_i);
			bool selected = (last_found_idx == line_i);

			// Draw row background highlights (PC and searched line)
			ImVec2 min_pos = ImGui::GetCursorScreenPos();
			ImVec2 max_pos = ImVec2(min_pos.x + ImGui::GetContentRegionAvail().x, min_pos.y + ImGui::GetTextLineHeight() + 2.0f);
			if (!e.is_label && e.offset == pc_cache) {
				ImGui::GetWindowDrawList()->AddRectFilled(min_pos, max_pos, ImGui::GetColorU32(ImVec4(0.0f, 0.8f, 0.0f, 0.12f)));
			}
			else if (selected) {
				ImGui::GetWindowDrawList()->AddRectFilled(min_pos, max_pos, ImGui::GetColorU32(ImVec4(0.2f, 0.5f, 0.9f, 0.15f)));
			}

			// 记录当前光标位置，实现控件叠加绘制
			ImVec2 pos = ImGui::GetCursorPos();

			// 绘制占位背景，响应用户点击逻辑（但不使用默认文本显示）
			if (ImGui::Selectable("##sel", selected, ImGuiSelectableFlags_AllowItemOverlap)) {
				if (!e.is_label) {
					selected_addr = e.offset;
					rejectedJump.reset();
				}
				if (e.xref_operand >= 0)
					JumpTo(e.xref_operand);
			}
			if (!e.is_label && ImGui::IsItemHovered()) {
				hovered_line = line_i;
				if (e.xref_operand>=0) ImGui::SetTooltip("0x%05X",static_cast<unsigned>(e.xref_operand));
			}

			// 光标回到本行的原点位置，准备绘制分色的文本内容
			ImGui::SetCursorPos(pos);
			RenderSyntaxHighlight(e);

			ImGui::PopID();
		}
	}
	if (need_roll) {
		float v = cur_col * ImGui::GetTextLineHeightWithSpacing();
		auto origv = ImGui::GetScrollY();
		if (v < origv || (v - origv > (ImGui::GetWindowHeight() - 200))) {
			ImGui::SetScrollY(v);
		}
		need_roll = false;
		selected_addr = codes[cur_col].offset;
	}
}

void CodeViewer::DrawMonitor() {
	if (m_emu != nullptr) {
		casioemu::Chipset& chipset = m_emu->chipset;
		std::string s = chipset.cpu.GetBacktrace();
		ImGui::InputTextMultiline("##as", (char*)s.c_str(), s.size(), ImVec2(ImGui::GetWindowWidth(), -1), ImGuiInputTextFlags_ReadOnly);
	}
}

void CodeViewer::JumpTo(uint32_t offset) {
	if (codes.empty()) return;
	int idx = 0;
	if (LookUp(offset,&idx).offset!=offset) {
		rejectedJump=offset;
		return;
	}
	rejectedJump.reset();
	cur_col = idx;
	need_roll = true;
}

void CodeViewer::Search(bool next) {
	search_failed = false;
	if (codes.empty())
		return;
	std::string needle = search_buf;
	if (needle.empty())
		return;

	// Normalize needle for Hex search
	if (search_mode == 0) { // Hex Pattern
		std::string hex_needle = "";
		for (char c : needle) {
			if (c != ' ')
				hex_needle += toupper(c);
		}
		needle = hex_needle;
	}
	else { // Instruction / Opcode
		   // Just make uppercase for case-insensitive search if desired, or keep as is.
		   // Assuming case-insensitive search for instruction mnemonics.
		std::transform(needle.begin(), needle.end(), needle.begin(), ::toupper);
	}

	int start_idx = next ? (last_found_idx + 1) : 0;
	if (start_idx >= codes.size())
		start_idx = 0;

	// If wrapping around or starting fresh, we loop through all codes starting from start_idx
	for (size_t i = 0; i < codes.size(); ++i) {
		int idx = (start_idx + i) % codes.size();
		const auto& ce = codes[idx];
		if (ce.is_label)
			continue;

		std::string haystack = ce.srcbuf;

		// Split haystack into Hex part and Instruction part
		// Format from PrepareDisasm: "%04X         " or "%04X %04X    " followed by instruction
		// Hex part is roughly first 13 characters.

		std::string hex_part;
		std::string instr_part(ce.InstructionText());
		if (m_emu->chipset.epscpu) {
			if (search_mode == 0) {
				char word[5]{};
				std::snprintf(word, sizeof(word), "%04X", m_emu->chipset.epscpu->ReadCodeWord(ce.offset));
				hex_part = word;
			}
		}
		else {
			hex_part = haystack.substr(0, 13);
		}

		// Clean hex part
		std::string hex_clean = "";
		for (char c : hex_part) {
			if (isalnum(c))
				hex_clean += c;
		}

		bool found = false;
		if (search_mode == 0) { // Hex Pattern
			if (hex_clean.find(needle) != std::string::npos) {
				found = true;
			}
		}
		else { // Instruction
			std::transform(instr_part.begin(), instr_part.end(), instr_part.begin(), ::toupper);
			if (instr_part.find(needle) != std::string::npos) {
				found = true;
			}
		}

		if (found) {
			last_found_idx = idx;
			cur_col = idx;
			need_roll = true;
			return;
		}
	}
	search_failed = true;
}

void CodeViewer::ExportDisassembly() {
#ifdef CASIOEMU_CORE_WEB
	std::filesystem::create_directories(WebDebuggerExportDir());
	const auto path = std::filesystem::path(WebDebuggerExportDir()) / "asm.txt";
	std::ofstream out(path);
	if (out.is_open()) {
		for (const auto& ce : codes) {
			if (ce.is_label) {
				out << ce.srcbuf << "\n";
			}
			else {
				out << "  " << std::string_view(ce.srcbuf,ce.instructionOffset) << ce.DisplayText() << "\n";
			}
		}
		out.close();
		WebDebuggerQueueDownload(path.string().c_str(), "asm.txt");
	}
#else
	SystemDialogs::SaveFileDialog("asm.txt", [&](std::filesystem::path pth) {
		std::ofstream out(pth);
		if (out.is_open()) {
			for (const auto& ce : codes) {
				if (ce.is_label) {
					out << ce.srcbuf << "\n";
				}
				else {
					out << "  " << std::string_view(ce.srcbuf,ce.instructionOffset) << ce.DisplayText() << "\n";
				}
			}
			out.close();
		}
	});
#endif
}
static void ExtractMnemAndOps(std::string_view sv, std::string& mnem, std::string& ops) {
	mnem.clear();
	ops.clear();
	while (!sv.empty() && std::isspace(sv.front()))
		sv.remove_prefix(1);

	// 提取指令名（遇到空格停止匹配指令名）
	size_t end = 0;
	while (end < sv.length() && std::isalpha(sv[end]))
		end++;
	mnem = std::string(sv.substr(0, end));
	for (char& c : mnem)
		c = std::toupper(c);

	// 提取剩下的部分作为操作数
	sv.remove_prefix(end);
	while (!sv.empty() && std::isspace(sv.front()))
		sv.remove_prefix(1);
	ops = std::string(sv);
}
static std::string GetInstructionHelp(const std::string& mnem, const std::string& ops) {
	if (mnem.empty())
		return "CodeViewer.Help.Unknown"_lc;

	std::string help;

	// 1. 基础指令解析
	if (mnem == "MOV")
		help = "CodeViewer.Help.MOV"_lc;
	else if (mnem == "L")
		help = "CodeViewer.Help.L"_lc;
	else if (mnem == "ST")
		help = "CodeViewer.Help.ST"_lc;
	else if (mnem == "ADD")
		help = "CodeViewer.Help.ADD"_lc;
	else if (mnem == "ADDC")
		help = "CodeViewer.Help.ADDC"_lc;
	else if (mnem == "SUB")
		help = "CodeViewer.Help.SUB"_lc;
	else if (mnem == "SUBC")
		help = "CodeViewer.Help.SUBC"_lc;
	else if (mnem == "CMP")
		help = "CodeViewer.Help.CMP"_lc;
	else if (mnem == "CMPC")
		help = "CodeViewer.Help.CMPC"_lc;
	else if (mnem == "AND")
		help = "CodeViewer.Help.AND"_lc;
	else if (mnem == "OR")
		help = "CodeViewer.Help.OR"_lc;
	else if (mnem == "XOR")
		help = "CodeViewer.Help.XOR"_lc;
	else if (mnem == "SLL")
		help = "CodeViewer.Help.SLL"_lc;
	else if (mnem == "SLLC")
		help = "CodeViewer.Help.SLLC"_lc;
	else if (mnem == "SRL")
		help = "CodeViewer.Help.SRL"_lc;
	else if (mnem == "SRLC")
		help = "CodeViewer.Help.SRLC"_lc;
	else if (mnem == "SRA")
		help = "CodeViewer.Help.SRA"_lc;
	else if (mnem == "PUSH")
		help = "CodeViewer.Help.PUSH"_lc;
	else if (mnem == "POP")
		help = "CodeViewer.Help.POP"_lc;
	else if (mnem == "MUL")
		help = "CodeViewer.Help.MUL"_lc;
	else if (mnem == "DIV")
		help = "CodeViewer.Help.DIV"_lc;
	else if (mnem == "LEA")
		help = "CodeViewer.Help.LEA"_lc;
	else if (mnem == "DAA")
		help = "CodeViewer.Help.DAA"_lc;
	else if (mnem == "DAS")
		help = "CodeViewer.Help.DAS"_lc;
	else if (mnem == "NEG")
		help = "CodeViewer.Help.NEG"_lc;
	else if (mnem == "SB")
		help = "CodeViewer.Help.SB"_lc;
	else if (mnem == "RB")
		help = "CodeViewer.Help.RB"_lc;
	else if (mnem == "TB")
		help = "CodeViewer.Help.TB"_lc;
	else if (mnem == "EI")
		help = "CodeViewer.Help.EI"_lc;
	else if (mnem == "DI")
		help = "CodeViewer.Help.DI"_lc;
	else if (mnem == "SC")
		help = "CodeViewer.Help.SC"_lc;
	else if (mnem == "RC")
		help = "CodeViewer.Help.RC"_lc;
	else if (mnem == "CPLC")
		help = "CodeViewer.Help.CPLC"_lc;
	else if (mnem == "SWI")
		help = "CodeViewer.Help.SWI"_lc;
	else if (mnem == "BRK")
		help = "CodeViewer.Help.BRK"_lc;
	else if (mnem == "RT")
		help = "CodeViewer.Help.RT"_lc;
	else if (mnem == "RTI")
		help = "CodeViewer.Help.RTI"_lc;
	else if (mnem == "INC")
		help = "CodeViewer.Help.INC"_lc;
	else if (mnem == "DEC")
		help = "CodeViewer.Help.DEC"_lc;
	else if (mnem == "NOP")
		help = "CodeViewer.Help.NOP"_lc;
	else if (mnem == "EXTBW")
		help = "CodeViewer.Help.EXTBW"_lc;
	else if (mnem == "BL")
		help = "CodeViewer.Help.BL"_lc;
	else if (mnem.front() == 'B') {
		if (mnem == "B") {
			help = "CodeViewer.Help.B"_lc;
		}
		else {
			help = "CodeViewer.Help.BCond"_lc;
			std::string cond = mnem.substr(1);
			help += " (";
			if (cond == "GE")
				help += "CodeViewer.Help.CondGE"_lc;
			else if (cond == "LT")
				help += "CodeViewer.Help.CondLT"_lc;
			else if (cond == "GT")
				help += "CodeViewer.Help.CondGT"_lc;
			else if (cond == "LE")
				help += "CodeViewer.Help.CondLE"_lc;
			else if (cond == "GES")
				help += "CodeViewer.Help.CondGES"_lc;
			else if (cond == "LTS")
				help += "CodeViewer.Help.CondLTS"_lc;
			else if (cond == "GTS")
				help += "CodeViewer.Help.CondGTS"_lc;
			else if (cond == "LES")
				help += "CodeViewer.Help.CondLES"_lc;
			else if (cond == "NE")
				help += "CodeViewer.Help.CondNE"_lc;
			else if (cond == "EQ")
				help += "CodeViewer.Help.CondEQ"_lc;
			else if (cond == "NV")
				help += "CodeViewer.Help.CondNV"_lc;
			else if (cond == "OV")
				help += "CodeViewer.Help.CondOV"_lc;
			else if (cond == "PS")
				help += "CodeViewer.Help.CondPS"_lc;
			else if (cond == "NS")
				help += "CodeViewer.Help.CondNS"_lc;
			else
				help += cond;
			help += ")";
		}
	}
	else {
		help = "CodeViewer.Help.NoHelp"_lc;
	}

	// 2. 寻址模式解析（针对 L, ST, INC, DEC, LEA 等可能包含内存操作的指令）
	if (ops.find("[") != std::string::npos) {
		help += "\n\n";
		help += "CodeViewer.Help.AddrTitle"_lc;
		help += " ";
		if (ops.find("[EA+]") != std::string::npos) {
			help += "CodeViewer.Help.AddrEAPlus"_lc;
		}
		else if (ops.find("[EA]") != std::string::npos) {
			help += "CodeViewer.Help.AddrEA"_lc;
		}
		else {
			size_t brk_start = ops.find("[");
			size_t reg_start = ops.find("ER");
			if (reg_start != std::string::npos && reg_start < brk_start) {
				// 例如：ER12[disp], ER14[disp] -> 寄存器相对寻址
				help += "CodeViewer.Help.AddrRegDisp"_lc;
			}
			else if (reg_start != std::string::npos && reg_start > brk_start) {
				// 例如：[ER0] -> 寄存器间接寻址
				help += "CodeViewer.Help.AddrRegInd"_lc;
			}
			else {
				// 例如：[disp] -> 绝对地址寻址
				help += "CodeViewer.Help.AddrAbs"_lc;
			}
		}
	}
	else if ((mnem == "L" || mnem == "ST") && !ops.empty() && ops.find(",") != std::string::npos) {
		// 如果 L 或 ST 后面没有括号，但是有操作数，可能是 DSR: 或者 直接绝对地址 / 立即数加载
		size_t comma = ops.find(",");
		std::string src_op = ops.substr(comma + 1);
		if (src_op.find("R") == std::string::npos) { // 没有使用寄存器作为源，通常是立即数或地址
			help += "\n\n";
			help += "CodeViewer.Help.AddrTitle"_lc;
			help += " ";
			help += "CodeViewer.Help.AddrImmOrAbs"_lc;
		}
	}

	return help;
}
void CodeViewer::RenderCore() {
	PollDisasm();
	PrepareDisasm();
	int h = ImGui::GetTextLineHeight() + 4;
	int w = ImGui::CalcTextSize("F").x;
	if (readyRevision != disasmRevision.load(std::memory_order_acquire) || codes.empty()) {
		ImGui::SetCursorPos(ImVec2(w * 2, h * 5));
		ImGui::TextUnformatted("CodeViewer.Loading"_lc);
		return;
	}
	auto& debug=casioemu::DebuggerFor(*m_emu);
	visibleBreakpoints.clear();
	for (const auto& bp:debug.ExecutionPoints()) visibleBreakpoints[bp.address]=bp;
	const auto pc=debug.Pc();
	const bool paused=m_emu->GetPaused();
	if (externalFocus.exchange(false,std::memory_order_acq_rel)) BringToFront();
	if (paused && (!core_was_paused || pc_cache!=pc)) JumpTo(pc);
	pc_cache=pc;
	core_was_paused=paused;
	ImVec2 sz;
	h *= 10;
	w *= max_col;
	sz.x = w;
	sz.y = h;
	std::string header = "";
	for (size_t i = first_col; i; i--) {
		if (codes[i].is_label) {
			if (codes[i].srcbuf[0] == '.') {
				if (header.empty()) {
					header = codes[i].srcbuf;
					header.resize(header.size() - 1);
				}
				continue;
			}
			std::string nh = codes[i].srcbuf;
			nh.resize(nh.size() - 1);
			if (header.empty())
				header = ".";
			header = nh + " > " + header;
			break;
		}
	}
	ImGui::TextUnformatted(header.c_str());
	ImGui::Separator();
	const float bottom_height = (2 + int(search_activated) + int(rejectedJump.has_value())) * ImGui::GetFrameHeightWithSpacing()
		+ (help_activated ? 45.0f + ImGui::GetStyle().ItemSpacing.y : 0.0f)
		+ ImGui::GetStyle().ItemSpacing.y;
	ImGui::BeginChild("##scrolling", ImVec2(0, -bottom_height));
	DrawContent();
	ImGui::EndChild();
	// ImGui::SameLine(); // ？？？
	ImGui::Separator();
	if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
		if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
			search_activated = true;
			search_focus = true;
		}
		if (search_activated && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
			search_activated = false;
		}
		// F5: Continue / Pause
		if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
			if (m_emu->GetPaused()) {
				RequestContinue();
			}
			else {
				debug.Pause();
				JumpTo(pc_cache);
			}
		}
		// F10: Trace (Step Over)
		if (m_emu->GetPaused() && ImGui::IsKeyPressed(ImGuiKey_F10, false)) {
			RequestTrace();
		}
		// F11: Step Into; Shift+F11: Step Out
		if (m_emu->GetPaused() && ImGui::IsKeyPressed(ImGuiKey_F11, false)) {
			if (ImGui::GetIO().KeyShift) RequestStepOut();
			else RequestStep();
		}
		// Ctrl+G: Go to PC
		if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_G, false)) {
			JumpTo(pc_cache);
		}
		// F3: Find next
		if (search_activated && ImGui::IsKeyPressed(ImGuiKey_F3, false)) {
			Search(true);
		}
	}
	// Bottom controls
	// First line: Search
	if (search_activated) {
		ImGui::TextUnformatted("CodeViewer.Search"_lc);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(150);
		if (search_focus) {
			ImGui::SetKeyboardFocusHere();
			search_focus = false;
		}
		if (ImGui::InputText("##search", search_buf, sizeof(search_buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
			Search(false);
		}
		if (ImGui::IsItemActive()) {
			search_failed = false;
		}
		ImGui::SameLine();
		const char* items[] = {"CodeViewer.Hex"_lc, "CodeViewer.Inst"_lc};
		ImGui::SetNextItemWidth(100);
		ImGui::Combo("##search_mode", &search_mode, items, IM_ARRAYSIZE(items));
		ImGui::SameLine();
		if (ImGui::Button("CodeViewer.Find"_lc)) {
			Search(false);
		}
		ImGui::SameLine();
		if (UIHelpers::ButtonWithShortcut("CodeViewer.Next"_lc, "F3")) {
			Search(true);
		}
		if (search_failed) {
			ImGui::SameLine();
			ImGui::TextColored(UIHelpers::kColorError, "Not found");
		}
	}
	if (help_activated) {
		ImGui::BeginChild("##help_panel", ImVec2(0, 30*1.5)); // 高度稍微增加以适应多行说明

		std::string help_text = "CodeViewer.Help.DefaultPrompt"_lc;
		if (hovered_line >= 0 && hovered_line < codes.size() && !codes[hovered_line].is_label) {
			std::string mnem, ops;
			ExtractMnemAndOps(codes[hovered_line].InstructionText(), mnem, ops);
			help_text = GetInstructionHelp(mnem, ops);
		}

		// 自动换行显示帮助内容
		ImGui::TextWrapped("%s", help_text.c_str());

		// 靠右放置一个关闭按钮
		ImGui::SameLine(ImGui::GetWindowWidth() - 30);
		if (ImGui::Button("X")) {
			help_activated = false;
		}

		ImGui::EndChild();
	}
	if (rejectedJump)
		ImGui::TextColored(~UIHelpers::kColorWarning,"%s: 0x%05X","Web.Invalid"_lc,*rejectedJump);
	// Second line: Goto and Control
	ImGui::TextUnformatted("CodeViewer.Goto"_lc);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::CalcTextSize("000000").x);
	ImGui::InputText("##input", adrbuf, 8);
	if (adrbuf[0] != '\0' && ImGui::IsItemFocused()) {
		uint32_t addr = strtol(adrbuf, 0, 16);
		JumpTo(addr);
	}
	ImGui::SameLine();
	if (m_emu->GetPaused()) {
		if (UIHelpers::ButtonWithShortcut("CodeViewer.Step"_lc, "F11")) {
			RequestStep();
		}
		ImGui::SameLine();
		if (UIHelpers::ButtonWithShortcut("CodeViewer.Trace"_lc, "F10")) {
			RequestTrace();
		}
		ImGui::SameLine();
		if (UIHelpers::ButtonWithShortcut("CodeViewer.JumpOut"_lc, "Shift+F11")) {
			RequestStepOut();
		}
		ImGui::SameLine();
		if (UIHelpers::ButtonWithShortcut("CodeViewer.Continue"_lc, "F5")) {
			RequestContinue();
		}
		ImGui::SameLine();
		if (m_emu->chipset.epscpu || m_emu->chipset.t4x) {
			if (ImGui::Button("Free Run"))
				RequestContinue(false);
			ImGui::SameLine();
			ImGui::BeginDisabled(selected_addr == static_cast<uint32_t>(-1));
			if (ImGui::Button("Run to cursor"))
				RequestRunTo(selected_addr);
			ImGui::EndDisabled();
			ImGui::SameLine();
		}
	}
	else {
		if (UIHelpers::ButtonWithShortcut("CodeViewer.Pause"_lc, "F5")) {
			debug.Pause();
			JumpTo(pc_cache);
		}
		ImGui::SameLine();
	}
	if (UIHelpers::ButtonWithShortcut("CodeViewer.GotoPC"_lc, "Ctrl+G")) {
		JumpTo(pc_cache);
	}
	ImGui::SameLine();
	if (ImGui::Button("CodeViewer.Export"_lc)) {
		ExportDisassembly();
	}
	ImGui::SameLine();
	ImGui::Checkbox("CodeViewer.ShowHelp"_lc, &help_activated);
}

void CodeViewer::RequestStep() {
	casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::StepInto);
}

void CodeViewer::RequestTrace() {
	casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::StepOver);
}

bool CodeViewer::RequestStepOut() {
	return casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::StepOut);
}

void CodeViewer::RequestContinue(bool honor_breakpoints) {
	casioemu::DebuggerFor(*m_emu).Run(honor_breakpoints?casioemu::DebugRun::Continue:casioemu::DebugRun::FreeRun);
}

void CodeViewer::RequestRunTo(uint32_t word_address) {
	casioemu::DebuggerFor(*m_emu).Run(casioemu::DebugRun::RunTo,word_address);
}

void CodeViewer::AddBreakpoint(uint32_t address) {
	casioemu::DebuggerFor(*m_emu).Configure(casioemu::ExecutionBreakpoint{address,true});
}
void CodeViewer::RemoveBreakpoint(uint32_t address) {
	casioemu::DebuggerFor(*m_emu).RemoveExecution(address);
}
void CodeViewer::ClearBreakpoints() {
	casioemu::DebuggerFor(*m_emu).ClearExecution();
}
std::vector<uint32_t> CodeViewer::GetBreakpoints() const {
	std::vector<uint32_t> result;
	for (const auto& bp:casioemu::DebuggerFor(*m_emu).ExecutionPoints())
		if (bp.enabled) result.push_back(bp.address);
	return result;
}
size_t CodeViewer::GetBreakpointCount() const {
	return casioemu::DebuggerFor(*m_emu).ExecutionPoints().size();
}

std::vector<CodeElem> CodeViewer::GetDisassembly(uint32_t address, size_t count) const {
	std::vector<CodeElem> result;
	const std::lock_guard lock(codesMutex);
	if (codes.empty() || count == 0)
		return result;
	result.reserve(count);
	for (const auto& line : codes) {
		if (!line.is_label && line.offset < address)
			continue;
		if (line.is_label && result.empty())
			continue;
		result.push_back(line);
		if (!line.is_label && --count == 0)
			break;
	}
	return result;
}
