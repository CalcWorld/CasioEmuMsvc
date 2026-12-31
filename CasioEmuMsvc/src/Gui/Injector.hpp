#pragma once
#include "Emulator.hpp"
#include "Ui.hpp"
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include "../Rop/CustomInjection.hpp"
#include <vector>

struct InjectorData {
	char addr[10];
	char data[65536];
};

class Injector : public UIWindow {
private:
	char data_buf[1024];
	std::vector<InjectorData> injectors;
	std::vector<casioemu::rop::CustomInjection> customInjections;
	std::mutex injectionMutex;
	std::thread reloadThread;
	bool needsReload;
	std::atomic<bool> isReloading;
	std::atomic<bool> isShuttingDown;
	std::string injectionFilePath;
	using FileTime = std::filesystem::file_time_type;
	enum class ReloadState { None, Loaded, Empty, Invalid, ReadFailed };
	struct ReloadResult {
		std::string path;
		std::optional<FileTime> modified;
		ReloadState state = ReloadState::None;
		casioemu::rop::ParseError error{};
		std::vector<casioemu::rop::CustomInjection> entries;
	};
	// Only pendingReload is shared with the reader thread. The displayed
	// list and last checked file are owned by the ImGui thread.
	std::optional<ReloadResult> pendingReload;
	ReloadResult checkedReload;

	int current_tab = 0;
	char strbuf[65536];
	double feedback_time = 0.0;
	std::string feedback_msg;
	bool is_feedback_error = false;
	void SetFeedback(const std::string& msg, bool is_error = false) {
		feedback_msg = msg;
		feedback_time = ImGui::GetTime();
		is_feedback_error = is_error;
	}

	void InitCustomInjectionsFile();
	void ConsumeReload();
	bool ApplyInjection(const casioemu::rop::CustomInjection& inj, bool& show_info, std::string& info_msg);
	static std::optional<FileTime> GetFileModifiedTime(const std::string& filepath);
	void AsyncLoadCustomInjections();
	void BackgroundReload(const std::string& path, std::optional<FileTime> modified);

public:
	Injector();
	~Injector();
	void RenderCore() override;
	void RenderInjectorTab(InjectorData& inj, int index, bool& show_info, std::string& info_msg);
	void RenderCustomInjectTab(bool& show_info, std::string& info_msg);
};
