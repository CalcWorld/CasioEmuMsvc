#pragma once
#include <cstdint>
#include <optional>

namespace casioemu {
	struct CalculatorKeyState {
		bool valid{}, pressed{}, latched{};
		std::int64_t owner{-1};
	};
	class Peripheral* CreateKeyboard(class Emulator& emu);

	// Forward declaration if Button struct is not fully defined here
	// struct Button;
	class IKeyboardAutomation {
	public:
		/// Press or release the button matching the given KI/KO bit indices (0-based).
		virtual void Key(int ki, int ko, bool pressed) = 0;
		/// Release all non-stuck buttons programmatically.
		virtual void ReleaseAll() = 0;
		/// Press/release a button by raw kiko code byte (same encoding as ModelInfo::buttons[].kiko).
		virtual void PressCode(uint8_t code, bool pressed) = 0;
		// Frontends map their events and hit-test their panel, then send a
		// calculator key code. Owner identifies a press, not a platform key.
		virtual void ApplyKey(uint8_t code, bool down, bool latch, std::int64_t owner, bool matchOwner) = 0;
		virtual CalculatorKeyState StateOf(uint8_t code) const = 0;
		virtual std::optional<bool> Diagnostics() const = 0;
		virtual bool SetDiagnostics(bool enabled) = 0;
		virtual ~IKeyboardAutomation() = default;
	};
} // namespace casioemu
