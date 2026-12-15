#include "Audio.h"
#include <typeinfo>
#include <cstring>
#include "Platform/Clock.hpp"
#include <mutex>
#include "Chipset/Chipset.hpp"
#include "Chipset/MMU.hpp"
namespace casioemu {
	class AudioDriver : public Peripheral, public IBuzzer {
		BuzzerState state;
		std::mutex stateMutex;

		static uint8_t read(MMURegion* region, size_t address) {
			auto& self = *static_cast<AudioDriver*>(region->userdata);
			std::lock_guard lock(self.stateMutex);
			return self.state.read(unsigned(address - 0xf2c0), platform::Milliseconds());
		}
		static void write(MMURegion* region, size_t address, uint8_t value) {
			auto& self = *static_cast<AudioDriver*>(region->userdata);
			std::lock_guard lock(self.stateMutex);
			self.state.write(unsigned(address - 0xf2c0), value, platform::Milliseconds());
		}
		MMURegion MD0CON{}, MD0TMP{}, MD0TL{};

	public:
		void* QueryInterface(const char* name) override {
			return std::strcmp(name, typeid(IBuzzer).name()) == 0 ? static_cast<IBuzzer*>(this) : nullptr;
		}
		BuzzerState::Tone tone(uint64_t now) override {
			std::lock_guard lock(stateMutex);
			return state.tone(now);
		}
		void Reset() override {
			std::lock_guard lock(stateMutex);
			state = {};
			state.setRunning(true, platform::Milliseconds());
		}
		AudioDriver(Emulator& emu) : Peripheral(emu) {
			block_bit = 4;
			MD0CON.Setup(0xF2C0, 1, "Buzzer/MD0CON", this, read, write, emulator);
			MD0TMP.Setup(0xF2C1, 1, "Buzzer/MD0TMP", this, read, write, emulator);
			MD0TL.Setup(0xF2C2, 2, "Buzzer/MD0TL", this, read, write, emulator);
		}
		void Initialise() override {
			std::lock_guard lock(stateMutex);
			state.setRunning(true, platform::Milliseconds());
		}
		void Uninitialise() override {
			std::lock_guard lock(stateMutex);
			state.setRunning(false, platform::Milliseconds());
		}
	};
	Peripheral* CreateBuzzerDriver(Emulator& emu) {
		return new AudioDriver(emu);
	}
} // namespace casioemu
