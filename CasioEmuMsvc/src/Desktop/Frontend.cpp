#include "Platform/Log.hpp"
#include "Frontend.hpp"
#include "RendererBackend.h"
#include "Ext/vibration.h"
#include "Chipset/Chipset.hpp"
#include "Peripheral/Audio.h"
#include "Peripheral/Keyboard.hpp"
#include "Peripheral/Screen.hpp"
#include "Platform/Clock.hpp"
#include <cstring>
#include <algorithm>
#include <climits>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace casioemu {
	namespace {
		constexpr int SHAPE_PADDING = 2;
		SDL_Rect ExpandRect(const SDL_Rect& rect, int padding) {
			return {
				rect.x - padding,
				rect.y - padding,
				std::max(1, rect.w + padding * 2),
				std::max(1, rect.h + padding * 2)};
		}

		std::string BuildButtonShapeSvg(const ButtonInfo& button, const SDL_Rect& shape_rect) {
			std::ostringstream stream;
			stream << "<svg xmlns=\"http://www.w3.org/2000/svg\" "
				   << "xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
				   << "width=\"" << shape_rect.w << "\" height=\"" << shape_rect.h << "\" "
				   << "viewBox=\"" << shape_rect.x << ' ' << shape_rect.y << ' ' << shape_rect.w << ' ' << shape_rect.h << "\">"
				   << "<style>*{fill:#fff!important;stroke:none!important;opacity:1!important;fill-opacity:1!important;}</style>"
				   << button.svg_defs
				   << button.svg_shape
				   << "</svg>";
			return stream.str();
		}

		bool HasSvgExtension(const std::string& path) {
			const auto ext = std::filesystem::path(path).extension().string();
			if (ext.size() != 4)
				return false;
			return (ext[0] == '.') &&
				(ext[1] == 's' || ext[1] == 'S') &&
				(ext[2] == 'v' || ext[2] == 'V') &&
				(ext[3] == 'g' || ext[3] == 'G');
		}

		std::string ReadBinaryFile(const std::string& path) {
			std::ifstream stream(path, std::ios::binary);
			if (!stream)
				return {};
			return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
		}

		SDL_Texture* CreateSizedSvgTexture(SDL_Renderer* renderer, const std::string& svg, int width, int height) {
			if (!renderer || svg.empty() || width <= 0 || height <= 0)
				return nullptr;
			SDL_RWops* rw = SDL_RWFromConstMem(svg.data(), static_cast<int>(svg.size()));
			if (!rw)
				return nullptr;
			SDL_Surface* surface = IMG_LoadSizedSVG_RW(rw, width, height);
			SDL_RWclose(rw);
			if (!surface) {
				casioemu::logger::Warn("Emulator","IMG_LoadSizedSVG_RW failed for interface SVG: %s",IMG_GetError());
				return nullptr;
			}
			SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
			SDL_FreeSurface(surface);
			if (texture)
				SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
			return texture;
		}

		SDL_Renderer* TryCreateRendererWithTargetTexture(SDL_Window* window, const std::string& driver_label, std::string& errors) {
			struct RendererAttempt {
				Uint32 flags;
				const char* label;
			};
			const RendererAttempt attempts[] = {
				{SDL_RENDERER_ACCELERATED | SDL_RENDERER_TARGETTEXTURE, "accelerated target texture"},
				{SDL_RENDERER_TARGETTEXTURE, "target texture"},
				{0, "default"}
			};

			for (const auto& attempt : attempts) {
				SDL_ClearError();
				SDL_Renderer* result = SDL_CreateRenderer(window, -1, attempt.flags);
				if (!result) {
					errors += driver_label;
					errors += ", ";
					errors += attempt.label;
					errors += ": ";
					errors += SDL_GetError();
					errors += "\n";
					continue;
				}

				SDL_RendererInfo info{};
				if (SDL_GetRendererInfo(result, &info) == 0 && (info.flags & SDL_RENDERER_TARGETTEXTURE)) {
					casioemu::logger::Info("Emulator","Using SDL renderer '%s' (%s, %s, flags=0x%x)",info.name?info.name:"unknown",driver_label.c_str(),attempt.label,info.flags);
					return result;
				}

				errors += driver_label;
				errors += ", ";
				errors += attempt.label;
				errors += ": renderer does not support target textures\n";
				SDL_DestroyRenderer(result);
			}

			return nullptr;
		}

		SDL_Renderer* CreateRendererWithTargetTexture(SDL_Window* window) {
			const char* initial_hint_value = SDL_GetHint(SDL_HINT_RENDER_DRIVER);
			const std::string initial_hint = initial_hint_value ? initial_hint_value : "";
			const std::string initial_label = initial_hint.empty() ? "current renderer hint" : "renderer hint '" + initial_hint + "'";
			std::string errors;

			SDL_Renderer* result = TryCreateRendererWithTargetTexture(window, initial_label, errors);
			if (result)
				return result;

			if (!initial_hint.empty()) {
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, nullptr);
				result = TryCreateRendererWithTargetTexture(window, "SDL default renderer selection", errors);
				if (result)
					return result;
			}

			if (initial_hint != "software") {
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
				result = TryCreateRendererWithTargetTexture(window, "software renderer hint", errors);
				if (result)
					return result;
			}

			if (initial_hint.empty())
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, nullptr);
			else
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, initial_hint.c_str());
			SDL_SetError("No SDL renderer with target texture support is available.\n%s", errors.c_str());
			return nullptr;
		}
	}

	// ImGui and legacy plugins address the single locally presented device.
	// Native server instances never register a desktop frontend.
	namespace { DesktopFrontend* active_frontend = nullptr; }

	DesktopFrontend* DesktopFrontend::For(Emulator& owner) {
		return active_frontend && &active_frontend->emu == &owner ? active_frontend : nullptr;
	}

	DesktopFrontend::DesktopFrontend(Emulator& owner)
		: emu(owner), screen_output(*this) {
		interface_background = emu.ModelDefinition.sprites["rsd_interface"];
		if (interface_background.dest.x != 0 || interface_background.dest.y != 0)
			PANIC("rsd_interface must have dest x and y coordinate zero\n");

		auto width = interface_background.dest.w;
		auto height = interface_background.dest.h;
		try {
			std::size_t pos;

			auto width_iter = emu.argv_map.find("width");
			if (width_iter != emu.argv_map.end()) {
				width = std::stoi(width_iter->second, &pos, 0);
				if (pos != width_iter->second.size())
					PANIC("width parameter has extraneous trailing characters\n");
			}

			auto height_iter = emu.argv_map.find("height");
			if (height_iter != emu.argv_map.end()) {
				height = std::stoi(height_iter->second, &pos, 0);
				if (pos != height_iter->second.size())
					PANIC("height parameter has extraneous trailing characters\n");
			}
		}
		catch (std::invalid_argument const&) {
			PANIC("invalid width/height parameter\n");
		}
		catch (std::out_of_range const&) {
			PANIC("out of range width/height parameter\n");
		}
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "best");
		window = SDL_CreateWindow(
			std::string(emu.ModelDefinition.model_name).c_str(),
			SDL_WINDOWPOS_UNDEFINED,
			SDL_WINDOWPOS_UNDEFINED,
			width, height,
			SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
		if (!window)
			PANIC("SDL_CreateWindow failed: %s",SDL_GetError());
		SetPreferredRendererDriverHint();
		renderer = CreateRendererWithTargetTexture(window);
		if (!renderer)
			PANIC("SDL_CreateRenderer failed: %s",SDL_GetError());

		interface_is_svg = HasSvgExtension(emu.ModelDefinition.interface_path);
		std::string interface_path;
		if (emu.model_resources) {
			const auto interface_data = emu.ReadModelResource(emu.ModelDefinition.interface_path);
			if (interface_is_svg) interface_svg_data.assign(interface_data.begin(), interface_data.end());
			SDL_RWops* rw = SDL_RWFromConstMem(interface_data.data(), static_cast<int>(interface_data.size()));
			interface_surface = rw ? IMG_Load_RW(rw, 1) : nullptr;
		}
		else {
			interface_path = emu.GetModelFilePath(emu.ModelDefinition.interface_path);
			if (interface_is_svg) interface_svg_data = ReadBinaryFile(interface_path);
			interface_surface = IMG_Load(interface_path.c_str());
		}
		if (!interface_surface) {
			// SDL image I/O can embed a full path; retain the useful reason and name.
			if (emu.model_resources) {
				PANIC("IMG_Load failed: %s",IMG_GetError());
			} else {
				PANIC("IMG_Load failed for %s: %s",casioemu::ModelResourceNameForLog(emu.ModelDefinition.interface_path).c_str(),ImageFileErrorForLog(interface_path).c_str());
			}
		}
		interface_texture = SDL_CreateTextureFromSurface(renderer, interface_surface);

		BuildKeys();
		emu_rect = {0, 0, width, height};
		StartAudio();
		emu.vibration = [](unsigned duration) { Vibration::vibrate(duration); };
		active_frontend = this;
		emu.StartDesktopScheduler();
	}

	DesktopFrontend::~DesktopFrontend() {
		emu.StopScheduler();
		emu.vibration = {};
		StopAudio();
		if (active_frontend == this) active_frontend = nullptr;
		screen_output.Stop();
		ResetRenderResources();
		SDL_DestroyTexture(scaled_interface_texture);
		SDL_DestroyTexture(interface_texture);
		SDL_FreeSurface(interface_surface);
		SDL_DestroyRenderer(renderer);
		SDL_DestroyWindow(window);
	}

	void DesktopFrontend::Frame() {
		// std::lock_guard<decltype(access_mx)> access_lock(access_mx);
		const bool board_interface = !emu.ModelDefinition.board_path.empty() &&
			interface_background.dest.w > 0 && interface_background.dest.h > 0;
		if (board_interface) {
			int w, h;
			SDL_GetWindowSize(window, &w, &h);
			auto wf = (double)w / interface_background.dest.w;
			auto hf = (double)h / interface_background.dest.h;
			auto uf = std::min(wf, hf);
			SDL_Rect dest{};
			dest.w = std::max(1, static_cast<int>(interface_background.dest.w * uf));
			dest.h = std::max(1, static_cast<int>(interface_background.dest.h * uf));
			dest.x = (w - dest.w) / 2;
			dest.y = (h - dest.h) / 2;

			bool face_available = true;
			if (interface_is_svg) {
				if (!scaled_interface_texture || scaled_interface_texture_w != dest.w || scaled_interface_texture_h != dest.h) {
					if (scaled_interface_texture)
						SDL_DestroyTexture(scaled_interface_texture);
					scaled_interface_texture = CreateSizedSvgTexture(renderer, interface_svg_data, dest.w, dest.h);
					scaled_interface_texture_w = dest.w;
					scaled_interface_texture_h = dest.h;
				}
				face_available = scaled_interface_texture != nullptr;
			}

			if (face_available) {
				SDL_SetRenderTarget(renderer, nullptr);
				SDL_RenderSetViewport(renderer, nullptr);
				SDL_RenderSetClipRect(renderer, nullptr);
				SDL_RenderSetScale(renderer, 1.0f, 1.0f);
#ifndef SINGLE_WINDOW
				SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
				SDL_RenderClear(renderer);
#endif
				if (interface_is_svg) {
					SDL_SetTextureColorMod(scaled_interface_texture, 255, 255, 255);
					SDL_SetTextureAlphaMod(scaled_interface_texture, 255);
					SDL_RenderCopy(renderer, scaled_interface_texture, nullptr, &dest);
				}
				else {
					SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
					SDL_RenderFillRect(renderer, &dest);
					SDL_SetTextureColorMod(interface_texture, 255, 255, 255);
					SDL_SetTextureAlphaMod(interface_texture, 255);
					SDL_Rect tmp = SdlRect(interface_background.src);
					SDL_RenderCopy(renderer, interface_texture, &tmp, &dest);
				}

				SDL_Rect old_viewport{};
				float old_scale_x = 1.0f, old_scale_y = 1.0f;
				SDL_RenderGetViewport(renderer, &old_viewport);
				SDL_RenderGetScale(renderer, &old_scale_x, &old_scale_y);
				SDL_RenderSetViewport(renderer, &dest);
				SDL_RenderSetScale(renderer, static_cast<float>(uf), static_cast<float>(uf));
				RenderDevice();
				SDL_RenderSetScale(renderer, old_scale_x, old_scale_y);
				SDL_RenderSetViewport(renderer, &old_viewport);
				emu_rect = dest;
				return;
			}
		}

		const int render_target_w = interface_background.dest.w;
		const int render_target_h = interface_background.dest.h;

		// create texture `tx` with the same format as `interface_texture`
		Uint32 format;
		SDL_QueryTexture(interface_texture, &format, nullptr, nullptr, nullptr);
		SDL_Texture* tx = SDL_CreateTexture(renderer, format, SDL_TEXTUREACCESS_TARGET, render_target_w, render_target_h);

		// render on `tx`
		SDL_SetRenderTarget(renderer, tx);
		SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
		SDL_RenderClear(renderer);
		SDL_SetTextureColorMod(interface_texture, 255, 255, 255);
		SDL_SetTextureAlphaMod(interface_texture, 255);
		SDL_Rect tmp = SdlRect(interface_background.src);
		SDL_RenderCopy(renderer, interface_texture, &tmp, nullptr);
		RenderDevice();

		// resize and copy `tx` to screen
		SDL_SetRenderTarget(renderer, nullptr);
		SDL_RenderSetViewport(renderer, nullptr);
		SDL_RenderSetClipRect(renderer, nullptr);
		SDL_RenderSetScale(renderer, 1.0f, 1.0f);
#ifndef SINGLE_WINDOW
		SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
		SDL_RenderClear(renderer);
#endif
		int w, h;
		SDL_GetWindowSize(window, &w, &h);
		auto wf = (double)w / render_target_w;
		auto hf = (double)h / render_target_h;
		auto uf = std::min(wf, hf);
		SDL_Rect dest{};
		dest.w = render_target_w * uf;
		dest.h = render_target_h * uf;
		dest.x = (w - dest.w) / 2;
		dest.y = (h - dest.h) / 2; // Centre it
		SDL_RenderCopy(renderer, tx, nullptr, &dest);
		emu_rect = dest;
		SDL_DestroyTexture(tx);
	}

std::vector<uint8_t> DesktopFrontend::CaptureSnapshotPreview() const {
#ifdef CASIOEMU_CORE_WEB
    return {};
#else
    if (!renderer) return {};

    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer, &w, &h);
    if (w <= 0 || h <= 0) return {};

    // Create surface to receive pixel data
    SDL_Surface* surface = SDL_CreateRGBSurface(0, w, h, 32,
        0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000);
    if (!surface) return {};

    if (SDL_RenderReadPixels(renderer, nullptr, surface->format->format,
                             surface->pixels, surface->pitch) != 0) {
        SDL_FreeSurface(surface);
        return {};
    }

    // Scale down to ~200x100 for thumbnail (preserve aspect)
    int targetW = 200, targetH = 0;
    if (w > 0 && h > 0) {
        targetH = static_cast<int>(static_cast<float>(h) * targetW / w);
        if (targetH < 1) targetH = 1;
    }
    SDL_Surface* thumb = SDL_CreateRGBSurface(0, targetW, targetH, 32,
        0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000);
    if (thumb) {
        SDL_Rect dst = {0, 0, targetW, targetH};
        SDL_BlitScaled(surface, nullptr, thumb, &dst);
        SDL_FreeSurface(surface);
        surface = thumb;
    }

    // Preserve the legacy BMP preview stored in SNAP v1 archives.
    size_t bmpBound = static_cast<size_t>(surface->w) * surface->h * 4 + 54 + 1024;
    std::vector<uint8_t> bmpBuf(bmpBound, 0);
    SDL_RWops* rwMem = SDL_RWFromMem(bmpBuf.data(), static_cast<int>(bmpBound));
    if (!rwMem) { SDL_FreeSurface(surface); return {}; }

    int saveResult = SDL_SaveBMP_RW(surface, rwMem, 0);
    Sint64 written = SDL_RWtell(rwMem);
    SDL_RWclose(rwMem);
    SDL_FreeSurface(surface);

    if (saveResult != 0 || written <= 0) return {};
    bmpBuf.resize(static_cast<size_t>(written));
    return bmpBuf;
#endif
}

	void DesktopFrontend::BuildButtonShape(KeyVisual& button, const ButtonInfo& info) {
		if (info.svg_shape.empty())
			return;

		button.shape_rect = ExpandRect(button.rect, SHAPE_PADDING);
		const std::string svg = BuildButtonShapeSvg(info, button.shape_rect);
		SDL_RWops* rw = SDL_RWFromConstMem(svg.data(), static_cast<int>(svg.size()));
		if (!rw) {
			casioemu::logger::Warn("Keyboard","SDL_RWFromConstMem failed for SVG button shape: %s",SDL_GetError());
			return;
		}

		SDL_Surface* loaded = IMG_Load_RW(rw, 1);
		if (!loaded) {
			casioemu::logger::Warn("Keyboard","IMG_Load_RW failed for SVG button shape: %s",IMG_GetError());
			return;
		}

		SDL_Surface* surface = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_RGBA32, 0);
		SDL_FreeSurface(loaded);
		if (!surface) {
			casioemu::logger::Warn("Keyboard","SDL_ConvertSurfaceFormat failed for SVG button shape: %s",SDL_GetError());
			return;
		}

		button.shape_rect.w = surface->w;
		button.shape_rect.h = surface->h;
		button.shape_alpha.assign(static_cast<size_t>(surface->w) * static_cast<size_t>(surface->h), 0);
		for (int y = 0; y < surface->h; ++y) {
			auto* row = reinterpret_cast<uint8_t*>(surface->pixels) + y * surface->pitch;
			for (int x = 0; x < surface->w; ++x) {
				Uint8 r = 0, g = 0, b = 0, a = 0;
				auto* pixel_ptr = reinterpret_cast<Uint32*>(row + x * surface->format->BytesPerPixel);
				const Uint32 pixel = *pixel_ptr;
				SDL_GetRGBA(pixel, surface->format, &r, &g, &b, &a);
				button.shape_alpha[static_cast<size_t>(y) * static_cast<size_t>(surface->w) + static_cast<size_t>(x)] = a;
				*pixel_ptr = SDL_MapRGBA(surface->format, 255, 255, 255, a);
			}
		}

		button.shape_texture = SDL_CreateTextureFromSurface(renderer, surface);
		SDL_FreeSurface(surface);
		if (!button.shape_texture) {
			casioemu::logger::Warn("Keyboard","SDL_CreateTextureFromSurface failed for SVG button shape: %s",SDL_GetError());
			button.shape_alpha.clear();
			return;
		}
		SDL_SetTextureBlendMode(button.shape_texture, SDL_BLENDMODE_BLEND);
	}

	void DesktopFrontend::DestroyButtonShapes() {
		for (auto& button : keys) {
			if (button.shape_texture) {
				SDL_DestroyTexture(button.shape_texture);
				button.shape_texture = nullptr;
			}
			button.shape_alpha.clear();
		}
	}

	bool DesktopFrontend::ButtonContainsPoint(const KeyVisual& button, int x, int y) const {
		if (button.shape_texture && !button.shape_alpha.empty()) {
			if (x < button.shape_rect.x || y < button.shape_rect.y ||
				x >= button.shape_rect.x + button.shape_rect.w || y >= button.shape_rect.y + button.shape_rect.h) {
				return false;
			}
			const int local_x = x - button.shape_rect.x;
			const int local_y = y - button.shape_rect.y;
			const size_t index = static_cast<size_t>(local_y) * static_cast<size_t>(button.shape_rect.w) + static_cast<size_t>(local_x);
			return index < button.shape_alpha.size() && button.shape_alpha[index] > 24;
		}
		return button.rect.x <= x && button.rect.y <= y && button.rect.x + button.rect.w > x && button.rect.y + button.rect.h > y;
	}


	void DesktopFrontend::BuildKeys() {
		for (const auto& button : emu.ModelDefinition.buttons) {
			auto add = [&](const std::string& name) {
				const auto key = SDL_GetKeyFromName(name.c_str());
				if (key != SDLK_UNKNOWN) keymap.emplace(key, static_cast<uint8_t>(button.kiko));
			};
			add(button.keyname);
			std::string alias;
			if (button.keyname.starts_with("Keypad "))
				alias = button.keyname == "Keypad Enter" ? "Return" : button.keyname.substr(7);
			else if (button.keyname == "Return") alias = "Keypad Enter";
			else if (button.keyname == "enter") alias = "Return";
			else if (button.keyname == "Backspace") alias = "Delete";
			else if (button.keyname == "Delete") alias = "Backspace";
			else alias = "Keypad " + button.keyname;
			add(alias);
			auto& view = keys.emplace_back();
			view.code = static_cast<uint8_t>(button.kiko);
			view.rect = SdlRect(button.rect);
			BuildButtonShape(view, button);
		}
	}

	void DesktopFrontend::RenderKeys() {
		auto* keyboard = emu.chipset.QueryInterface<IKeyboardAutomation>();
		if (!keyboard) return;
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
		const std::lock_guard lock(emu.access_mx);
		for (const auto& view : keys) {
			const auto key = keyboard->StateOf(view.code);
			if (view.shape_texture) {
				if (!key.pressed) continue;
				SDL_SetTextureColorMod(view.shape_texture, key.latched ? 180 : 0, 0, 0);
				SDL_SetTextureAlphaMod(view.shape_texture, key.latched ? 150 : 127);
				SDL_RenderCopy(renderer, view.shape_texture, nullptr, &view.shape_rect);
				SDL_SetTextureColorMod(view.shape_texture, 255, 255, 255);
				SDL_SetTextureAlphaMod(view.shape_texture, 255);
			} else {
				if (key.latched) SDL_SetRenderDrawColor(renderer, 127, 0, 0, 127);
				else SDL_SetRenderDrawColor(renderer, 0, 0, 0, key.pressed ? 127 : 40);
				SDL_RenderFillRect(renderer, &view.rect);
			}
		}
	}

	void DesktopFrontend::UIEvent(const SDL_Event& event) {
		auto* keyboard = emu.chipset.QueryInterface<IKeyboardAutomation>();
		if (!keyboard) return;
		// Hit-testing is entirely in the frontend. The core sees a calculator
		// key code and a generic contact owner, never SDL events or coordinates.
		auto point = [&](double x, double y, bool down, bool latch, std::int64_t owner) {
			if (emu_rect.w <= 0 || emu_rect.h <= 0) return;
			const int bx = int((x - emu_rect.x) * interface_background.dest.w / emu_rect.w);
			const int by = int((y - emu_rect.y) * interface_background.dest.h / emu_rect.h);
			for (const auto& view : keys) {
				if (!ButtonContainsPoint(view, bx, by)) continue;
				keyboard->ApplyKey(view.code, down, latch, owner, true);
				break;
			}
		};
		switch (event.type) {
		case SDL_FINGERDOWN:
		case SDL_FINGERUP: {
			int w, h;
			SDL_GetWindowSize(window, &w, &h);
			point(event.tfinger.x * w, event.tfinger.y * h, event.type == SDL_FINGERDOWN, false, event.tfinger.fingerId);
			break;
		}
		case SDL_MOUSEBUTTONDOWN:
		case SDL_MOUSEBUTTONUP:
			if (event.button.button == SDL_BUTTON_LEFT ||
				(event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_RIGHT))
				point(event.button.x, event.button.y, event.type == SDL_MOUSEBUTTONDOWN, event.button.button == SDL_BUTTON_RIGHT, -1);
			break;
		case SDL_KEYDOWN:
		case SDL_KEYUP: {
			const bool down = event.type == SDL_KEYDOWN;
			const auto key = event.key.keysym.sym;
			if (down && key == SDLK_F12) {
#ifndef CASIOEMU_CORE_WEB
				if (event.key.keysym.mod & KMOD_CTRL) {
					if (recording_active.load()) recording_stop_requested.store(true);
					else recording_requested.store(true);
				} else screenshot_requested.store(true);
#endif
				break;
			}
			if (down && key == SDLK_F11) {
				if (event.key.keysym.mod & KMOD_LCTRL) {
					const std::lock_guard lock(emu.access_mx);
					emu.chipset.Reset();
				} else if (auto mode = keyboard->Diagnostics()) keyboard->SetDiagnostics(!*mode);
				break;
			}
			if (const auto it = keymap.find(key); it != keymap.end())
				keyboard->ApplyKey(it->second, down, false, static_cast<std::int64_t>(static_cast<std::uint32_t>(key)) + (1LL << 32), false);
			break;
		}
		}
	}


	void DesktopFrontend::ResetRenderResources() {
		DestroyButtonShapes();
		sprite_textures.clear();
#ifndef CASIOEMU_CORE_WEB
		pixel_texture.Reset();
#endif
	}

	void DesktopFrontend::RenderDevice() {
		RenderKeys();
		auto* screen = emu.chipset.QueryInterface<IScreenFrameProvider>();
		if (!screen) return;
		ScreenAlphaFrame frame;
		screen->CaptureAlpha(frame);
		if (!frame.layout) return;
		if (active_layout != frame.layout) {
			sprite_textures.clear();
			sprite_textures.resize(frame.layout->sprites.size());
			active_layout = frame.layout;
		}
		const auto& layout = *frame.layout;
		if (!emu.ModelDefinition.enable_new_screen || !layout.captureOutput)
			SDL_SetTextureColorMod(interface_texture, layout.ink.r, layout.ink.g, layout.ink.b);
		for (size_t i = 1; i < layout.sprites.size(); ++i) {
			if (i >= layout.present.size() || !layout.present[i]) continue;
			const auto alpha = static_cast<uint8_t>(std::clamp(int(frame.alpha[i - 1]), 0, 255));
			if (alpha)
				RenderModelSprite(renderer, interface_texture, &sprite_textures[i], layout.sprites[i], layout.ink, alpha);
		}
		const auto lcd = SdlRect(layout.lcd);
#ifndef CASIOEMU_CORE_WEB
		if (layout.pixelLayer)
			pixel_texture.Render(renderer, lcd, layout.width, layout.height, layout.ink, frame.alpha.data());
#endif
		if (layout.captureOutput) {
			screen_output.Render({renderer, interface_texture, interface_surface, &layout.sprites, &layout.present,
				&layout.ink, frame.alpha.data(), layout.width, layout.height, lcd, layout.pixelLayer});
		} else {
			SDL_SetTextureAlphaMod(interface_texture, 255);
			SDL_SetTextureColorMod(interface_texture, 255, 255, 255);
		}
	}

	void DesktopFrontend::StartAudio() {
		buzzer = emu.chipset.QueryInterface<IBuzzer>();
		if (!buzzer || SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return;
		audio_initialised = true;
		SDL_AudioSpec spec{};
		spec.freq = BuzzerState::sampleRate;
		spec.format = AUDIO_S16SYS;
		spec.channels = 1;
#ifdef __EMSCRIPTEN__
		spec.samples = 512;
#else
		spec.samples = 64;
#endif
		spec.userdata = this;
		spec.callback = AudioCallback;
		audio_device = SDL_OpenAudioDevice(nullptr, 0, &spec, nullptr, 0);
		if (audio_device) SDL_PauseAudioDevice(audio_device, 0);
	}

	void DesktopFrontend::StopAudio() {
		if (audio_device) SDL_CloseAudioDevice(audio_device);
		if (audio_initialised) SDL_QuitSubSystem(SDL_INIT_AUDIO);
	}

	void DesktopFrontend::AudioCallback(void* instance, Uint8* stream, int bytes) {
		auto& self = *static_cast<DesktopFrontend*>(instance);
		const auto pulse = self.buzzer->tone(platform::Milliseconds());
		if (!pulse.audible || !pulse.period) {
			std::memset(stream, 0, bytes);
			if (!pulse.period) self.audio_sample = 0;
			return;
		}
		auto* samples = reinterpret_cast<std::int16_t*>(stream);
		for (int i = 0; i < bytes / 2; ++i)
			samples[i] = self.audio_sample++ % pulse.period < pulse.high ? 16384 : 0;
	}

} // namespace casioemu
