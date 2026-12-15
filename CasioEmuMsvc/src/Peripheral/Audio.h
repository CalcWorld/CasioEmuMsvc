#pragma once
#include "BuzzerState.hpp"
namespace casioemu {
	struct IBuzzer {
		virtual BuzzerState::Tone tone(uint64_t now) = 0;
	protected:
		~IBuzzer() = default;
	};
	class Peripheral* CreateBuzzerDriver(class Emulator& emu);
}