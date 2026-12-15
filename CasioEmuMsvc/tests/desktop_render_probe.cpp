// GNU linker test probe, never linked into a release executable.
// The harness relinks the existing desktop target with --wrap=SDL_RenderPresent.
#include <SDL.h>
#include <imgui.h>
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Peripheral/Keyboard.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

extern casioemu::Emulator* m_emu;
extern "C" void __real_SDL_RenderPresent(SDL_Renderer*);

namespace {
	int skinFrames = 0, guiFrames = 0;
	bool pressed = false, released = false, sentQuit = false;
	bool hasPixels(SDL_Renderer* renderer) {
		int width = 0, height = 0;
		if (SDL_GetRendererOutputSize(renderer, &width, &height) || width < 10 || height < 10)
			return false;
		std::vector<std::uint32_t> rgba(static_cast<size_t>(width) * height);
		if (SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_RGBA32, rgba.data(), width * 4))
			return false;
		const auto [dark, light] = std::minmax_element(rgba.begin(), rgba.end());
		return *dark != *light;
	}

	void sendKey(SDL_Window* window, bool down) {
		SDL_Event key{};
		key.type = down ? SDL_KEYDOWN : SDL_KEYUP;
		key.key.windowID = SDL_GetWindowID(window);
		key.key.state = down ? SDL_PRESSED : SDL_RELEASED;
		key.key.keysym.sym = SDLK_1;
		key.key.keysym.scancode = SDL_SCANCODE_1;
		SDL_PushEvent(&key);
	}
}

extern "C" void __wrap_SDL_RenderPresent(SDL_Renderer* renderer) {
	auto* window = SDL_RenderGetWindow(renderer);
	if (window && std::strcmp(SDL_GetWindowTitle(window), "fixture-cwii") == 0) {
		if (skinFrames < 3 && hasPixels(renderer)) ++skinFrames;
		if (skinFrames && m_emu) {
			auto* keyboard = m_emu->chipset.QueryInterface<casioemu::IKeyboardAutomation>();
			if (keyboard) {
				static bool sentDown = false;
				if (!sentDown) {
					sendKey(window, true);
					sentDown = true;
				} else if (!pressed && keyboard->StateOf(0x11).pressed) {
					pressed = true;
					sendKey(window, false);
				} else if (pressed && !keyboard->StateOf(0x11).pressed) {
					released = true;
				}
			}
		}
	}
	else if (window && ImGui::GetCurrentContext() && guiFrames < 3) {
		const auto* data = ImGui::GetDrawData();
		if (data && data->Valid && data->TotalVtxCount > 0 &&
			ImGui::GetIO().BackendRendererName && hasPixels(renderer)) ++guiFrames;
	}

	if (!sentQuit && skinFrames >= 3 && guiFrames >= 3 && released) {
		std::printf("PASS SDL desktop: %d skin frames, %d rendered ImGui frames, key down/up\n", skinFrames, guiFrames);
		std::fflush(stdout);
		SDL_Event e{}; e.type = SDL_QUIT;
		SDL_PushEvent(&e);
		sentQuit = true;
	}
	__real_SDL_RenderPresent(renderer);
}
