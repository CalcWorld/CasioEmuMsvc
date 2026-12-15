#pragma once
#include <SDL.h>
#include <SDL_image.h>
#include <atomic>
#include <unordered_map>
#include "Desktop/SdlGeometry.hpp"
#include "Desktop/ScreenOutput.hpp"
#include "Desktop/ScreenRenderSupport.hpp"
#include "Emulator.hpp"

namespace casioemu {
struct IBuzzer;
struct ScreenLayout;

class DesktopFrontend {
public:
	Emulator& emu;

private:
	struct KeyVisual {
		uint8_t code{};
		SDL_Rect rect{}, shape_rect{};
		SDL_Texture* shape_texture{};
		std::vector<uint8_t> shape_alpha;
	};

	std::vector<KeyVisual> keys;
	std::unordered_map<SDL_Keycode, uint8_t> keymap;
	SpriteInfo interface_background{};
	SDL_Rect emu_rect{};
	SDL_Texture* scaled_interface_texture{};
	int scaled_interface_texture_w{}, scaled_interface_texture_h{};
	bool interface_is_svg{};
	std::string interface_svg_data;
	std::vector<SvgSpriteTextureCache> sprite_textures;
	std::shared_ptr<const ScreenLayout> active_layout;
#ifndef CASIOEMU_CORE_WEB
	PixelScreenTexture pixel_texture;
#endif
	IBuzzer* buzzer{};
	SDL_AudioDeviceID audio_device{};
	bool audio_initialised{};
	size_t audio_sample{};
	void StartAudio();
	void StopAudio();
	static void AudioCallback(void*, Uint8*, int);
	void BuildKeys();
	void BuildButtonShape(KeyVisual&, const ButtonInfo&);
	void DestroyButtonShapes();
	bool ButtonContainsPoint(const KeyVisual&, int x, int y) const;
	void RenderKeys();
	void RenderDevice();
	void ResetRenderResources();

public:
	SDL_Window* window{};
	SDL_Renderer* renderer{};
	SDL_Surface* interface_surface{};
	SDL_Texture* interface_texture{};
	std::atomic<bool> screenshot_requested{}, mirroring_requested{};
	std::atomic<bool> recording_requested{}, recording_stop_requested{}, recording_active{};
	std::atomic<unsigned> recording_frame_count{};
	std::atomic<int> capture_scale{3};
	std::atomic<uint32_t> capture_background_rgb{0xd6e3d6};

private:
	ScreenOutput screen_output;

public:

	explicit DesktopFrontend(Emulator&);
	~DesktopFrontend();
	DesktopFrontend(const DesktopFrontend&) = delete;
	DesktopFrontend& operator=(const DesktopFrontend&) = delete;
	static DesktopFrontend* For(Emulator&);
	void UIEvent(const SDL_Event&);
	void Frame();
	std::vector<uint8_t> CaptureSnapshotPreview() const;
};
}
