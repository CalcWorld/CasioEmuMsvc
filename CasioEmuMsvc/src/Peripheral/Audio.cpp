#include "Audio.h"
#include <typeinfo>
#include <cstring>
#include "Platform/Clock.hpp"
#include <mutex>
#include "Chipset/Chipset.hpp"
#include "Chipset/MMU.hpp"
#include "Emulator.hpp"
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

		size_t count = 0;
		static void audio_callback(void* userdata, Uint8* stream, int len) {
			((AudioDriver*)userdata)->real_callback((uint16_t*)stream, len >> 1);
		}
		void real_callback(uint16_t* stream, int len) {
			const auto pulse = tone(platform::Milliseconds());
			if (!pulse.audible) {
				std::memset(stream, 0, len * sizeof(*stream));
				if (!pulse.period) count = 0;
				return;
			}
			for (int i = 0; i < len; ++i)
				stream[i] = count++ % pulse.period < pulse.high ? 16384 : 0;
		}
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
			if (emu.headless || SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return;
			audioInitialized = true;

			SDL_AudioSpec desired_spec{};
			desired_spec.freq = BuzzerState::sampleRate;
			desired_spec.format = AUDIO_S16SYS;
			desired_spec.channels = 1;
#ifdef __EMSCRIPTEN__
			desired_spec.samples = 512;
#else
			desired_spec.samples = 64;
#endif
			desired_spec.userdata = this;
			desired_spec.callback = audio_callback;

			audio_device = SDL_OpenAudioDevice(
				NULL, 0, &desired_spec, NULL, 0);
		}
		bool audioInitialized = false;
		SDL_AudioDeviceID audio_device{};
		void Initialise() override {
			{
				std::lock_guard lock(stateMutex);
				state.setRunning(true, platform::Milliseconds());
			}
			if (audio_device) SDL_PauseAudioDevice(audio_device, 0);
		}
		void Uninitialise() override {
			if (audio_device) SDL_PauseAudioDevice(audio_device, 1);
			std::lock_guard lock(stateMutex);
			state.setRunning(false, platform::Milliseconds());
		}
		~AudioDriver() {
			if (audio_device) SDL_CloseAudioDevice(audio_device);
			if (audioInitialized) SDL_QuitSubSystem(SDL_INIT_AUDIO);
		}
	};
	Peripheral* CreateBuzzerDriver(Emulator& emu) {
		return new AudioDriver(emu);
	}
} // namespace casioemu
