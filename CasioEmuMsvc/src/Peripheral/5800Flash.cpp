#include "Platform/Clock.hpp"
#include "5800Flash.h"
#include "Chipset/MMU.hpp"
#include "Chipset/Chipset.hpp"
#include "Emulator.hpp"
#include <algorithm>
#include <fstream>
#include <cstring>

namespace casioemu {

	constexpr const char* FLASH_SAVE_PATH = "flash.dmp";
	constexpr uint32_t SAVE_INTERVAL_MS = 10 * 1000; // 10s
	class Flash2 : public casioemu::Peripheral {
	public:
		MMURegion flash;
		int flash_mode = 0;

		std::uint64_t nextSave{};
		void HostTick(std::uint64_t now) override {
			if (!nextSave || now < nextSave) return;
			nextSave = now + SAVE_INTERVAL_MS;
			SaveFlashData();
		}
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
        void PersistStorage() override {
            SaveFlashData();
            if (nextSave) nextSave=platform::Milliseconds()+SAVE_INTERVAL_MS;
        }
#endif
        Flash2(Emulator& emu) : casioemu::Peripheral(emu) {}

		void Initialise() override {
			LoadFlashData();
			flash.Setup(
				0x80000, 0x80000, "Flash/Fx5800PFlash", this,
				[](MMURegion* region, size_t offset) -> uint8_t {
					auto flash = static_cast<Flash2*>(region->userdata);
					auto fo = offset & 0x7ffff;
					if (flash->flash_mode == 6) {
						flash->flash_mode = 0;
						return 0x80;
					}
					return flash->emulator.chipset.flash_data[fo];
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					auto flash = static_cast<Flash2*>(region->userdata);
					auto fo = offset & 0x7ffff;
					switch (flash->flash_mode) {
					case 0:
						if (fo == 0xaaa && data == 0xaa) {
							flash->flash_mode = 1;
							return;
						}
						break;
					case 1:
						if (fo == 0x555 && data == 0x55) {
							flash->flash_mode = 2;
							return;
						}
						break;
					case 2:
						if (fo == 0xAAA && data == 0xA0) {
							flash->flash_mode = 3;
							return;
						}
						if (fo == 0xaaa && data == 0x80) {
							flash->flash_mode = 4;
							return;
						}
						break;
					case 3:
						flash->emulator.chipset.flash_data[fo] = data;
						flash->flash_mode = 0;
						return;
					case 4:
						if (fo == 0xAAA && data == 0xaa) {
							flash->flash_mode = 5;
							return;
						}
						break;
					case 5:
						if (fo == 0x555 && data == 0x55) {
							flash->flash_mode = 6;
							return;
						}
						break;
					case 6:
						if (fo == 0)
							memset(&flash->emulator.chipset.flash_data[fo], 0xff, 0x7fff);
						if (fo == 0x20000 || fo == 0x30000)
							memset(&flash->emulator.chipset.flash_data[fo], 0xff, 0xffff);
						return;
					case 7:
						if (fo == 0xaaa && data == 0xaa) {
							flash->flash_mode = 1;
							return;
						}
						break;
					}
					if (data == 0xf0) {
						flash->flash_mode = 0;
						return;
					}
					logger::Debug("Flash","Unknown command: %05x = %02x",static_cast<unsigned>(fo),static_cast<unsigned>(data));
				},
				emulator);

			nextSave = platform::Milliseconds() + SAVE_INTERVAL_MS;
		}

		void Uninitialise() override {
			nextSave = 0;
			SaveFlashData();
		}

		void SaveFlashData() {
			if (emulator.storage == Emulator::Storage::Host) return;
			try {
				emulator.WriteModelSessionResource(FLASH_SAVE_PATH, emulator.chipset.flash_data);
				logger::Info("Flash","Flash image saved to flash.dmp");
			}
			catch (...) {
				logger::Error("Flash","Failed to save flash image to flash.dmp");
			}
		}

		void LoadFlashData() {
			if (emulator.storage == Emulator::Storage::ModelFiles && emulator.HasModelResource(FLASH_SAVE_PATH)) {
				const auto data = emulator.ReadModelResource(FLASH_SAVE_PATH);
				std::copy_n(data.begin(), std::min(data.size(), emulator.chipset.flash_data.size()), emulator.chipset.flash_data.begin());
				logger::Info("Flash","Flash image loaded from flash.dmp");
			}
			else {
				logger::Info("Flash","Using default flash image");
			}
		}
	};

	Peripheral* CreateFx5800Flash(Emulator& emu) {
		return new Flash2(emu);
	}

} // namespace casioemu
