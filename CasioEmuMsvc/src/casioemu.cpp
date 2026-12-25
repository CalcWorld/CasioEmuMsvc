#include "Desktop/Frontend.hpp"
#include "Server/Arguments.hpp"
#include "Config.hpp"
#include "CrashHandler/CrashHandler.hpp"
#include "Gui/PopUpDisplay.h"
#include "Gui/ThemeManager.h"
#include "Ui.hpp"
#include "imgui_impl_sdl2.h"

#include "Emulator.hpp"
#include "Localization.h"
#include "Logger.hpp"
#include "Platform/Diagnostics.hpp"
#include "ModelConfig.h"
#include "SDL_events.h"
#include "SDL_keyboard.h"
#include "SDL_mouse.h"
#include "SDL_video.h"
#include <SDL.h>
#include <SDL_image.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <ostream>
#include <sstream>
#include <string>
#include <thread>
#if _WIN32
#include <Windows.h>
#include <combaseapi.h>
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#include "sdl_win32_extra.h"
#endif

#ifdef __ANDROID__
#include <unistd.h>
#endif
#ifdef ENABLE_SENTRY
#include <sentry.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <unistd.h>
#endif
#include "StartupUi/StartupUi.h"
#include <Gui.h>
#include <Plugin/PluginMan.h>
#include <ThemeManager.h>
#include "DiscordRPC.h"

#include "TouchMouseTranslator.h"

using namespace casioemu;
SDL_Surface* background;
SDL_Texture* bg_txt;

// Driver chain tried in order after a crash: default (auto) → opengl → software
static const char* kRendererDrivers[] = {"default", "opengl", "software"};
static const int kRendererDriverCount = 3;
static const char* kCrashLockFile = ".crash.switch_renderer";
static const char* kRendererHintFile = ".renderer_hint.cfg";

static std::string ReadRendererHint() {
	std::ifstream f(kRendererHintFile);
	if (!f.is_open())
		return "default";
	std::string s;
	std::getline(f, s);
	for (int i = 0; i < kRendererDriverCount; ++i)
		if (s == kRendererDrivers[i])
			return s;
	return "default";
}

static void WriteRendererHint(const std::string& driver) {
	std::ofstream f(kRendererHintFile, std::ios::trunc);
	if (f.is_open())
		f << driver;
}

static std::string NextRendererDriver(const std::string& current) {
	for (int i = 0; i < kRendererDriverCount - 1; ++i)
		if (current == kRendererDrivers[i])
			return kRendererDrivers[i + 1];
	return kRendererDrivers[kRendererDriverCount - 1];
}

static void TouchCrashLock() {
	std::ofstream f(kCrashLockFile, std::ios::trunc);
}

static void RemoveCrashLock() {
	std::filesystem::remove(kCrashLockFile);
}

static bool IsPointInImGuiWindow(float x, float y) {
	ImGuiContext* ctx = ImGui::GetCurrentContext();
	if (!ctx) {
		return false;
	}
	ImGuiContext& g = *ctx;
	ImVec2 p(x, y);

	ImGuiIO& io = ImGui::GetIO();

	if (io.WantCaptureMouse || ImGui::IsAnyItemActive()) {
		return true;
	}
	if (y < top_bar_size)
		return true;

	for (int i = g.Windows.Size - 1; i >= 0; --i) {
		ImGuiWindow* window = g.Windows[i];

		if (!window) {
			continue;
		}

		if (!window->WasActive || window->Hidden) {
			continue;
		}

		if ((window->Flags & ImGuiWindowFlags_NoMouseInputs) || (window->Flags & ImGuiWindowFlags_NoTitleBar)) {
			continue;
		}

		ImRect rect = window->OuterRectClipped;

		if (rect.Contains(p)) {
			return true;
		}
	}

	return false;
}

static Uint32 GetEventWindowId(const SDL_Event& event) {
	switch (event.type) {
	case SDL_WINDOWEVENT:
		return event.window.windowID;
	case SDL_KEYDOWN:
	case SDL_KEYUP:
		return event.key.windowID;
	case SDL_TEXTEDITING:
	case SDL_TEXTINPUT:
		return event.text.windowID;
	case SDL_MOUSEMOTION:
		return event.motion.windowID;
	case SDL_MOUSEBUTTONDOWN:
	case SDL_MOUSEBUTTONUP:
		return event.button.windowID;
	case SDL_MOUSEWHEEL:
		return event.wheel.windowID;
	default:
		return 0;
	}
}

static void ProcessImGuiEvent(const SDL_Event& event) {
#ifdef __ANDROID__
	if (event.type == SDL_TEXTINPUT) {
		ThemeManager::Instance().RegisterInputGlyphs(event.text.text);
	}
#endif
	ImGui_ImplSDL2_ProcessEvent(&event);
}

static bool IsScreenMirrorWindowEvent(const SDL_Event& event) {
	const Uint32 windowId = GetEventWindowId(event);
	if (windowId == 0) {
		return false;
	}
	SDL_Window* eventWindow = SDL_GetWindowFromID(windowId);
	return eventWindow && SDL_GetWindowData(eventWindow, SCREEN_MIRROR_WINDOW_DATA_KEY);
}

int main(int argc, char* argv[]) {
#ifdef _WIN32
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
	timeBeginPeriod(1);
	SetConsoleCP(65001); // Set to UTF8
	SetConsoleOutputCP(65001);
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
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
#ifdef ENABLE_SENTRY
	sentry_options_t* options = sentry_options_new();
	sentry_options_set_dsn(options, "https://335230bc5e18c7b25464556638c4cfdc@o4510804732018688.ingest.us.sentry.io/4510805048950784");
	// This is also the default-path. For further information and recommendations:
	// https://docs.sentry.io/platforms/native/configuration/options/#database-path
	sentry_options_set_database_path(options, ".sentry");
	sentry_options_set_release(options, "CasioEmuMsvc@" EMULATOR_VERSION);
#ifdef CASIOEMU_SENTRY_CRASH_LOG_CONTROL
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
#else
	// The legacy VS project's Sentry 0.10 SDK cannot disable callbacks only
	// during crashes. Leave upload behavior intact, but disable its own
	// verbose diagnostics rather than risk locking in an exception handler.
	sentry_options_set_debug(options,0);
#endif
#ifdef _WIN32
	ConfigureSentryCrashHandler(options);
#endif
	sentry_init(options);
	logger::Info("Sentry","Crash reporting initialized");
#endif
#ifdef __ANDROID__
	chdir(SDL_AndroidGetExternalStoragePath());
#elif defined(__APPLE__)
	char path[1024];
	uint32_t size = sizeof(path);
	if (_NSGetExecutablePath(path, &size) == 0) {
		char* last_slash = strrchr(path, '/');
		if (last_slash) {
			*last_slash = '\0';
			chdir(path);
		}
	}
#endif
	g_local.Load();
	ThemeManager::Instance().LoadSettings();

	DiscordRPC::Init();
  DiscordRPC::UpdatePresence("");

#ifndef __ANDROID__
	std::string rendererDriver = ReadRendererHint();
	bool previouslyCrashed = std::filesystem::exists(kCrashLockFile);
	if (previouslyCrashed) {
		rendererDriver = NextRendererDriver(rendererDriver);
		WriteRendererHint(rendererDriver);
		logger::Warn("Startup","Previous session crashed; switching renderer to %s",rendererDriver.c_str());

		char msg[256];
		snprintf(msg, sizeof(msg),
			"The previous session crashed.\n"
			"Automatically switching to the '%s' renderer backend.\n"
			"If crashes persist, try updating your GPU drivers.\n"
			"If you think this is a error, delete .renderer_hint.cfg to reset to default.",
			rendererDriver.c_str());
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "CasioEmuMsvc - Renderer Fallback", msg, nullptr);

		RemoveCrashLock();
	}
	if (rendererDriver != "default") {
		// SDL_RENDER_DRIVER is checked by SDL when creating a renderer
		SDL_SetHint(SDL_HINT_RENDER_DRIVER, rendererDriver.c_str());
		logger::Info("Startup","Renderer hint set to %s",rendererDriver.c_str());
	}
#endif

	std::shared_ptr<casioemu::ModelResourceStore> startup_resources;
	int sdlFlags = SDL_INIT_VIDEO | SDL_INIT_TIMER;
	if (SDL_Init(sdlFlags) != 0)
		PANIC("SDL_Init failed: %s",SDL_GetError());

	struct SdlLifetime { ~SdlLifetime() { IMG_Quit(); SDL_Quit(); } } sdlLifetime;
	int imgFlags = IMG_INIT_PNG;
	if (IMG_Init(imgFlags) != imgFlags)
		PANIC("IMG_Init failed: %s",IMG_GetError());
	if (argv_map["model"].empty()) {
		auto selection = sui_loop();
		argv_map["model"] = std::move(selection.model_path);
		startup_resources = std::move(selection.resources);
		if (argv_map["model"].empty()) {
      DiscordRPC::Shutdown();
			return -1;
	  }
	}

	// After startupui has done its job:
	// startupui doesn't need that.
#ifdef __ANDROID__
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
	SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#endif

	bool no_dbg = !argv_map["no_dbg"].empty();
	std::filesystem::path resourceRoot;
#ifdef __ANDROID__
	if (const char* storage = SDL_AndroidGetExternalStoragePath()) resourceRoot = storage;
#endif
	std::unique_ptr<Emulator> instance;
	try {
		instance = std::make_unique<Emulator>(argv_map, false, std::move(startup_resources), std::move(resourceRoot));
	} catch (const std::exception& error) {
		logger::Error("Startup","Cannot start model: %s",casioemu::ModelErrorForLog(error).c_str());
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "CasioEmuMsvc", error.what(), nullptr);
		DiscordRPC::Shutdown();
		return 2;
	}
	auto& emulator = *instance;
	DesktopFrontend frontend(emulator);
	m_emu = &emulator;

	// static std::atomic<bool> running(true);
	
	DiscordRPC::UpdatePresence(emulator.ModelDefinition.model_name);

#ifdef __ANDROID__
	TouchMouseTranslator touchTranslator(
		SDL_GetWindowID(frontend.window),

		[&](const SDL_Event& translatedEvent, TouchTarget target) {
			if (target == TouchTarget::ImGui) {
				ProcessImGuiEvent(translatedEvent);
				return;
			}

			frontend.UIEvent(translatedEvent);
		},

		[&](float x, float y) -> bool {
#ifdef SINGLE_WINDOW
			if (no_dbg) {
				return false;
			}
			return IsPointInImGuiWindow(x, y);
#else
			if (no_dbg || !guiCreated) {
				return false;
			}
			return IsPointInImGuiWindow(x, y);
#endif
		});
#endif
	bool guiCreated = false;
	auto frame_event = SDL_RegisterEvents(1);
	std::atomic_bool busy{false};
	std::atomic_bool rendering{true};
	std::thread renderTicker([&]() {
		SDL_Event se{};
		se.type = frame_event;
		se.user.windowID = SDL_GetWindowID(frontend.window);
		while (rendering.load(std::memory_order_relaxed)) {
			if (!busy.load(std::memory_order_relaxed))
				SDL_PushEvent(&se);
#ifdef __ANDROID__
			SDL_Delay(40);
#else
			SDL_Delay(1);
#endif
		}
	});
	struct StopRenderTicker {
		std::atomic_bool& running;
		std::thread& thread;
		void Stop() {
			running.store(false, std::memory_order_relaxed);
			if (thread.joinable()) thread.join();
		}
		~StopRenderTicker() { Stop(); }
	} renderGuard{rendering, renderTicker};
#ifdef DBG
	if (!no_dbg) {
		test_gui(&guiCreated, frontend.window, frontend.renderer);
		no_dbg = !guiCreated;
		background = no_dbg ? nullptr : IMG_Load("background.jpg");
		bg_txt = 0;
		if (background) {
			bg_txt = SDL_CreateTextureFromSurface(renderer, background);
			ThemeManager::Instance().ExtractAndApplyAutoTint(bg_txt, renderer);
		}
	}
#endif
#ifdef _WIN32
	EnableDarkTitleBar(GetSDLWindowHandle(frontend.window));
#endif
	SDL_ShowWindow(frontend.window);
	SDL_RaiseWindow(frontend.window);

#if defined(_WIN32) || defined(__ANDROID__)
	LoadPlugins();
#endif
	while (emulator.Running()) {
		SDL_Event event{};
		busy.store(false, std::memory_order_relaxed);
		DiscordRPC::Update();
		if (!SDL_PollEvent(&event))
			continue;
		busy.store(true, std::memory_order_relaxed);
		if (event.type == frame_event) {
			SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
			SDL_RenderClear(renderer);
			if (bg_txt) {
				int w, h;
				SDL_GetWindowSize(window, &w, &h);
				int bg_w, bg_h;
				SDL_QueryTexture(bg_txt, NULL, NULL, &bg_w, &bg_h);

				float window_aspect = (float)w / h;
				float bg_aspect = (float)bg_w / bg_h;

				SDL_Rect dst_rect;
				if (window_aspect > bg_aspect) {
					dst_rect.w = w;
					dst_rect.h = (int)(w / bg_aspect);
					dst_rect.x = 0;
					dst_rect.y = (h - dst_rect.h) / 2;
				}
				else {
					dst_rect.h = h;
					dst_rect.w = (int)(h * bg_aspect);
					dst_rect.x = (w - dst_rect.w) / 2;
					dst_rect.y = 0;
				}

				SDL_RenderCopy(renderer, bg_txt, NULL, &dst_rect);
			}
			SDL_SetRenderDrawColor(renderer, 0, 0, 0, 20);
			SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
			SDL_RenderFillRect(renderer, 0);
#ifdef SINGLE_WINDOW
			frontend.Frame();
			gui_loop();

#ifdef __ANDROID__
			touchTranslator.RenderDebug(renderer);
#endif

			SDL_RenderPresent(frontend.renderer);
#else
			if (!no_dbg) {
				gui_loop();
			}
			frontend.Frame();
			SDL_RenderPresent(frontend.renderer);
#endif
			if (!no_dbg) {
				ThemeManager::Instance().ProcessFontRebuild();
				if (ThemeManager::Instance().IsBgReloadRequested()) {
					SDL_DestroyTexture(bg_txt);
					SDL_FreeSurface(background);
					background = IMG_Load("background.jpg");
					if (background) {
						bg_txt = SDL_CreateTextureFromSurface(renderer, background);
						ThemeManager::Instance().ExtractAndApplyAutoTint(bg_txt, renderer);
					}
					ThemeManager::Instance().ClearBgReloadRequest();
				}
			}
			while (SDL_PollEvent(&event)) {
				if (event.type != frame_event)
					goto hld;
			}
			continue;
		}

	hld:
		int wid, hei;
		SDL_GetWindowSize(window, &wid, &hei);
		const Uint32 eventWindowId = GetEventWindowId(event);
		if (IsScreenMirrorWindowEvent(event)) {
			if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
				event.key.windowID = SDL_GetWindowID(frontend.window);
				frontend.UIEvent(event);
			}
			continue;
		}
		switch (event.type) {
		case SDL_QUIT:
			emulator.Shutdown();
			break;
		case SDL_WINDOWEVENT:
			switch (event.window.event) {
			case SDL_WINDOWEVENT_CLOSE:
				// The mirror event watcher can destroy its window before this queued
				// close event reaches the main loop. In that case SDL_GetWindowFromID
				// can no longer identify it, so only close the application for one of
				// the two actual application windows.
				if ((!frontend.window || eventWindowId != SDL_GetWindowID(frontend.window)) &&
					(!window || eventWindowId != SDL_GetWindowID(window))) {
					break;
				}
				emulator.Shutdown();
				break;
			case SDL_WINDOWEVENT_RESIZED:
				break;
			}
			break;
#ifdef __ANDROID__
		case SDL_FINGERDOWN:
		case SDL_FINGERUP:
		case SDL_FINGERMOTION:
			touchTranslator.HandleEvent(event, wid, hei);
			break;
#else
		case SDL_MOUSEBUTTONDOWN:
		case SDL_MOUSEBUTTONUP:
		case SDL_MOUSEMOTION:
#endif
		case SDL_KEYDOWN:
		case SDL_KEYUP:
		case SDL_TEXTINPUT:
		case SDL_MOUSEWHEEL:
#ifdef SINGLE_WINDOW
			ProcessImGuiEvent(event);
			if (ImGui::GetIO().WantCaptureMouse) {
				break;
			}
#else
			if (!no_dbg)
				if (guiCreated && eventWindowId != 0 && window && eventWindowId == SDL_GetWindowID(window)) {
					ProcessImGuiEvent(event);
					break;
				}
#endif
			[[fallthrough]];
		default:
			frontend.UIEvent(event);
			break;
		}
	}
	renderGuard.Stop();
	SDL_DestroyTexture(bg_txt);
	SDL_FreeSurface(background);
	if (guiCreated) gui_cleanup();
#ifdef ENABLE_SENTRY
	sentry_close();
#endif
  DiscordRPC::Shutdown();
	return 0;
};
