#include "Server/Arguments.hpp"
#include "Config.hpp"
#include "CrashHandler/CrashHandler.hpp"
#include "Platform/Diagnostics.hpp"
#include <cstdlib>
#include <filesystem>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <Windows.h>
#include <combaseapi.h>
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#include <shellapi.h>
#endif
#ifdef ENABLE_SENTRY
#include <sentry.h>
#endif

#ifndef CASIOEMU_NO_IMGUI
#include <SDL_main.h>
int RunImGui(std::map<std::string,std::string>);
#endif

using namespace casioemu;

#ifdef ENABLE_SENTRY
static bool StartSentry(bool worker) {
	if (std::getenv("CASIOEMU_DISABLE_SENTRY")) return false;
#ifdef __APPLE__
	// Finder may start the host in / and workers use a different working directory.
	const char* home = std::getenv("HOME");
	if (!home || !std::filesystem::path(home).is_absolute()) return false;
	const auto database = std::filesystem::path(home) / "Library/Caches/CasioEmu/sentry";
	std::error_code ec;
	std::filesystem::create_directories(database, ec);
	if (ec) return false;
#else
	const std::string database = ".sentry";
#endif
	sentry_options_t* options = sentry_options_new();
	if (!options) return false;
	// Workers report crashes independently without counting as user sessions.
	if (worker) sentry_options_set_auto_session_tracking(options, 0);
	const auto* dsn = std::getenv("SENTRY_DSN");
	sentry_options_set_dsn(options, dsn ? dsn : "https://335230bc5e18c7b25464556638c4cfdc@o4510804732018688.ingest.us.sentry.io/4510805048950784");
	sentry_options_set_database_path(options, database.c_str());
	sentry_options_set_release(options, "CasioEmuMsvc@" EMULATOR_VERSION);
	sentry_options_set_debug(options, 1);
	// Sentry may call its logger while processing a fatal crash. Never take
	// ordinary logger or file locks in that context, nor export SDK arguments.
	sentry_options_set_logger(options, [](sentry_level_t level,const char*,va_list,void*) {
		using L=logger::Level;
		const auto severity=level>=SENTRY_LEVEL_FATAL?L::Critical:level>=SENTRY_LEVEL_ERROR?L::Error:
			level>=SENTRY_LEVEL_WARNING?L::Warn:level>=SENTRY_LEVEL_INFO?L::Info:L::Debug;
		logger::Write(severity,"Sentry","SDK diagnostic (details omitted)");
	},nullptr);
	sentry_options_set_logger_enabled_when_crashed(options,0);
#ifdef _WIN32
	ConfigureSentryCrashHandler(options);
#endif
	return sentry_init(options) == 0;
}
#endif

#if defined(_WIN32) && defined(CASIOEMU_NO_IMGUI)
static int RunNative(int argc, char* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
#ifdef _WIN32
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
	timeBeginPeriod(1);
	SetConsoleCP(65001); // Set to UTF8
	SetConsoleOutputCP(65001);
	struct WindowsSession {
		HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		~WindowsSession() { if (SUCCEEDED(com)) CoUninitialize(); timeEndPeriod(1); }
	} windows;
#endif //  _WIN32

	auto argv_map = casioemu::ParseNativeArguments(argc, argv);
	const bool headless = argv_map.contains("headless") && argv_map.at("headless") != "0";
	const bool worker=headless && argv_map.contains("worker");
	if(headless && !worker)logger::AttachHeadlessConsole();
	std::filesystem::path logWorkingDirectory;
#if defined(__APPLE__) && !defined(__ANDROID__)
	if(!headless) {
		std::error_code ec;
		auto path=std::filesystem::absolute(argv[0],ec);
		if(!ec)logWorkingDirectory=path.parent_path();
	}
#endif
	logger::Session diagnostics(worker?logger::Process::Worker:headless?logger::Process::Headless:
		logger::Process::Desktop,argv_map,logWorkingDirectory);
#ifdef ENABLE_SENTRY
	struct Reporting {
		bool active;
		~Reporting() {
			if (!active) return;
			sentry_close();
#ifdef _WIN32
			RestoreLocalCrashHandler();
#endif
		}
	} reporting{StartSentry(worker)};
	if (reporting.active) {
		sentry_set_tag("process", worker ? "worker" : headless ? "headless" : "desktop");
		logger::Info("Sentry","Crash reporting initialized");
	} else {
#ifdef _WIN32
		RestoreLocalCrashHandler();
#endif
		logger::Warn("Sentry","Crash reporting disabled or unavailable");
	}
#endif
	if (headless) {
#if !defined(__ANDROID__) && !defined(CASIOEMU_NO_NATIVE_SERVER)
		return RunWebServer(argv_map, argv[0]);
#else
		logger::Error("Startup","This desktop build does not include the native server.");
		return 2;
#endif
	}
#if defined(CASIOEMU_WEBVIEW_WINDOWS) || defined(CASIOEMU_WEBVIEW_LINUX) || defined(CASIOEMU_WEBVIEW_MACOS)
	if (!argv_map.contains("imgui") || argv_map.at("imgui") == "0") {
#ifdef CASIOEMU_WEBVIEW_WINDOWS
		return RunWindowsWebView(std::move(argv_map), argv[0]);
#elif defined(CASIOEMU_WEBVIEW_MACOS)
		return RunMacWebView(std::move(argv_map), argv[0]);
#else
		return RunLinuxWebView(std::move(argv_map), argv[0]);
#endif
	}
#endif
#ifndef CASIOEMU_NO_IMGUI
	return RunImGui(std::move(argv_map));
#else
	logger::Error("Startup","This build does not include ImGui.");
	return 2;
#endif
}

#if defined(_WIN32) && defined(CASIOEMU_NO_IMGUI)
// Both Release and Debug parse the same Unicode command line as SDL2main.
static int WindowsMain() {
	int count = 0;
	auto wide = CommandLineToArgvW(GetCommandLineW(), &count);
	if (!wide) return 2;
	std::vector<std::string> args(count);
	std::vector<char*> pointers(count + 1);
	for (int i = 0; i < count; ++i) {
		auto size = WideCharToMultiByte(CP_UTF8,0,wide[i],-1,nullptr,0,nullptr,nullptr);
		if (!size) { LocalFree(wide); return 2; }
		args[i].resize(size);
		if (!WideCharToMultiByte(CP_UTF8,0,wide[i],-1,args[i].data(),size,nullptr,nullptr)) {
			LocalFree(wide);
			return 2;
		}
		pointers[i] = args[i].data();
	}
	LocalFree(wide);
	return RunNative(count, pointers.data());
}
int WINAPI WinMain(HINSTANCE,HINSTANCE,LPSTR,int) { return WindowsMain(); }
int main() { return WindowsMain(); }
#endif
