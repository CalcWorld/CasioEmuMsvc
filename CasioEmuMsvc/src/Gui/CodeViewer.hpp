#pragma once
#include "Ui.hpp"
#include "Chipset/CoreDebug.hpp"
#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <chrono>
#include <future>
#include <mutex>
#include <vector>
struct CodeElem {
	uint32_t offset;
	char srcbuf[80];
	bool is_label;
	uint8_t instructionOffset = 0;
	int xref_operand = -1;

	// Keep the raw listing buffer for the v2 plugin and instruction search.
	std::string presentation;
	std::string_view InstructionText() const {
		return is_label ? std::string_view{} : std::string_view(srcbuf + instructionOffset);
	}
	std::string_view DisplayText() const {
		return presentation.empty()?InstructionText():std::string_view(presentation);
	}
};

enum EmuDebugFlag {
	DEBUG_BREAKPOINT = 1,
	DEBUG_STEP = 2,
	DEBUG_RET_TRACE = 4
};
class CodeViewer : public UIWindow {
private:
	std::map<uint32_t,casioemu::ExecutionBreakpoint> visibleBreakpoints;
	std::vector<CodeElem> codes;
	std::vector<casioemu::DebugConnection> debugConnections;
	mutable std::mutex codesMutex;
	std::future<std::vector<CodeElem>> disasmJob;
	std::atomic<uint64_t> disasmRevision{1};
	uint64_t requestedRevision = 0, readyRevision = 0;
	std::atomic<bool> externalFocus{false};
	void PollDisasm();
	std::string src_path;
	char adrbuf[9]{0};
	int max_row = 0;
	int max_col = 0;
	int cur_col = 0;
	int first_col = 0;

	bool core_was_paused = false;
	bool need_roll = false;
	bool search_activated = false;
	bool help_activated = true;
	bool search_focus = false;
	int hovered_line = 0;
	uint32_t selected_addr = -1;
	std::optional<uint32_t> rejectedJump;

	// Search related
	char search_buf[256]{0};
	int search_mode = 0; // 0: Hex, 1: Instruction
	int last_found_idx = -1;
	bool search_failed = false;

public:
	CodeViewer() : UIWindow("Code") {
#ifndef CASIOEMU_CORE_WEB
		PrepareDisasm();
#endif
		SetupHooks();
	}
	~CodeViewer() override;
	void SetupHooks();
	void PrepareDisasm();
	void ExternalBP();
	CodeElem LookUp(uint32_t offset, int* idx = 0);
	void RenderCore() override;
	void DrawContent();
	void DrawMonitor();
	void JumpTo(uint32_t offset);
	void RequestStep();
	void RequestTrace();
	bool RequestStepOut();
	void RequestContinue(bool honor_breakpoints = true);
	void RequestRunTo(uint32_t word_address);
	void AddBreakpoint(uint32_t address);
	void RemoveBreakpoint(uint32_t address);
	void ClearBreakpoints();
	std::vector<uint32_t> GetBreakpoints() const;
	std::vector<CodeElem> GetDisassembly(uint32_t address, size_t count) const;
	void Search(bool next);
	void ExportDisassembly();
	size_t GetBreakpointCount() const;
};
