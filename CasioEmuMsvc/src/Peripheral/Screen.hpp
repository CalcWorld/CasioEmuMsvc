#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include "ModelInfo.h"

namespace casioemu {
	// TI SmartView display callbacks. Physical ROMs also issue SWI 4 before
	// writing the segmented LCD row; observing it does not consume the SWI.
	class ITiSvDisplay {
	public:
		static constexpr int FrameBytes = 192 * 64 / 8;
		virtual void SetTiSvStatus(uint32_t status) = 0;
		virtual void SetTiSvFrame(const std::array<uint8_t, FrameBytes>& frame) = 0;
		virtual ~ITiSvDisplay() = default;
	};
	// Pixel response is hardware output, not a window, texture, or paint time.
	// The historical exporter uses a 192-column stride; row zero is the
	// status/segment plane. A single publication supplies body and indicators.
	struct ScreenLayout {
		std::vector<SpriteInfo> sprites;
		std::vector<uint8_t> present;
		ColourInfo ink{};
		Rect lcd{};
		int width{}, height{};
		bool pixelLayer{true}, captureOutput{true};
	};
	struct ScreenAlphaFrame {
		static constexpr int Stride = 192;
		static constexpr int Rows = 66;
		static constexpr int Capacity = Rows * Stride;
		std::array<float, Capacity> alpha{};
		std::shared_ptr<const ScreenLayout> layout;
		bool pixelLayer{true};
	};

	class IScreenFrameProvider {
	public:
		virtual void UpdateFrameAlpha() = 0;
		virtual void CaptureAlpha(ScreenAlphaFrame& out) = 0;
		virtual int GetFrameWidth() const = 0;
		virtual int GetFrameHeight() const = 0;
		virtual void WriteFrameRgba(uint8_t* out, int r, int g, int b) const = 0;
		virtual int GetStatusAlphaCount() const = 0;
		virtual const char* StatusSpriteName(int index) const { return nullptr; }
		virtual void WriteStatusAlpha(uint8_t* out, int max_len) const = 0;
		virtual ~IScreenFrameProvider() = default;
	};

	class Peripheral* CreateScreen(class Emulator& emulator);
}
