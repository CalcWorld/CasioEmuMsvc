#pragma once
#include <cstdint>

namespace casioemu {
	// Advance on register access as well as audio requests. A silent host has
	// no audio callbacks, but firmware still observes the one-shot ending.
	struct BuzzerState {
		static constexpr unsigned sampleRate = 44100;
		static constexpr unsigned oneShotMs = 313;
		struct Tone {
			unsigned period{}, high{};
			uint8_t tempo{};
			uint64_t deadline{};
			bool audible{};
		};

		// Both the desktop mixer and remote clients use this pulse definition.
		Tone tone(uint64_t now) {
			advance(now);
			if (!running || !control) return {};
			static constexpr unsigned periods[]{108,215,323,431,538,646,754,861};
			const unsigned period = periods[length & 7];
			const unsigned duty = (length >> 8) & 15;
			const bool muted = (tempo <= 1 && now % 256 < 128) ||
				(tempo == 1 && now % 2000 < 1000);
			return {period, period * (duty ? duty : 1) / 16, tempo,
				tempo == 2 ? started + oneShotMs : 0, !muted};
		}
		uint8_t control{}, tempo{};
		uint16_t length{};
		uint64_t started{};
		bool running{};

		void advance(uint64_t now) {
			if (!running || !control || tempo != 2) return;
			// Original one-shot threshold: 441000 / 32 samples at 44100 Hz.
			if (now >= started && now - started >= oneShotMs) control = tempo = 0;
		}
		void setRunning(bool enabled, uint64_t now) {
			advance(now);
			if (enabled && !running) started = now;
			running = enabled;
		}
		uint8_t read(unsigned reg, uint64_t now) {
			advance(now);
			switch (reg) {
			case 0: return control;
			case 1: return tempo;
			case 2: return length & 7;
			default: return (length >> 8) & 15;
			}
		}
		void write(unsigned reg, uint8_t data, uint64_t now) {
			advance(now);
			switch (reg) {
			case 0:
				if (!control && (data & 1)) started = now;
				control = data & 1;
				break;
			case 1:
				if (tempo != 2 && (data & 3) == 2) started = now;
				tempo = data & 3;
				break;
			case 2: length = (length & 0xf00) | (data & 7); break;
			case 3: length = (length & 7) | ((data & 15) << 8); break;
			}
		}
	};
}
