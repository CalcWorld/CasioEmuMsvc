#include "Platform/Clock.hpp"
#include "Keyboard.hpp"
#include "KeyboardLayout.hpp"
#include "Chipset/T4xCore.hpp"

#include "Chipset/Chipset.hpp"
#include "Chipset/MMU.hpp"
#include "Emulator.hpp"
#include "Logger.hpp"
#include "ModelInfo.h"
#include "ePSCpu.h"
#include <ML620Ports.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace casioemu {
	namespace {
		uint32_t MinimumPressDuration(int hardware_id) {
			const auto* descriptor = FindHardwareDescriptor(static_cast<unsigned short>(hardware_id));
			return descriptor ? descriptor->minimum_press_ms : 25;
		}

	}

	class Keyboard : public Peripheral, public IKeyboardAutomation {
		MMURegion region_ko_mask, region_ko, region_ki, region_input_mode, region_input_filter;
		uint16_t keyboard_out, keyboard_out_mask;
		uint8_t keyboard_in, input_mode, input_filter, keyboard_ghost[8], ki_ghost[8];
		uint8_t keyboard_in_override{};
		uint8_t keyboard_in_last, input_filter_last;

		bool real_hardware;
		MMURegion region_ready_emu, region_ko_emu, region_ki_emu, region_pd_emu;
		uint8_t keyboard_ready_emu, keyboard_out_emu, keyboard_in_emu, keyboard_pd_emu;

		int emu_ki_readcount, emu_ko_readcount;

		uint8_t has_input;
		size_t EXI0INT = 0;

		struct Button {
			enum ButtonType {
				BT_NONE,
				BT_BUTTON,
				BT_POWER,
				BT_RESET
			} type{};
			uint16_t ko_bit{};
			uint8_t ki_bit{};
			uint8_t code{};
			bool pressed{}, stuck{};
			uint32_t pressTime{};
			std::uint64_t releaseAt{};
			std::int64_t pressingFingerId{-1}; // ID of the finger currently pressing this button
		} buttons[BUTTON_SLOT_COUNT];

		bool p0, p1, p146;

	public:
		using Peripheral::Peripheral;

		void Initialise();
		void Reset();
		void Tick();
		void HostTick(std::uint64_t now) override;
		void PressButton(Button& button, bool stick, std::int64_t fingerId);
		void ResetEpsCpuForPowerButton(Button& button);
		bool TryReleaseButton(Button& button, bool immediately=false);
		void ExecuteDelayedRelease(size_t button_index);
		void SetCoreButtonState(Button& button, bool pressed);
		void StartInject();
		void StoreKeyLog();
		void ReleaseAll();
		void RecalculateKI();
		void RecalculateGhost();
		void RecalculateEmuInput(); // Declaration for new function
		void* QueryInterface(const char* name) override {
			if (strcmp(name, typeid(IKeyboardAutomation).name()) == 0) {
				return (IKeyboardAutomation*)this;
			}
			return 0;
		}
		void SaveState(std::ostream& os) override {
			os.write(reinterpret_cast<const char*>(&keyboard_out), sizeof(keyboard_out));
			os.write(reinterpret_cast<const char*>(&keyboard_out_mask), sizeof(keyboard_out_mask));
			os.write(reinterpret_cast<const char*>(&keyboard_in), sizeof(keyboard_in));
			os.write(reinterpret_cast<const char*>(&input_mode), sizeof(input_mode));
			os.write(reinterpret_cast<const char*>(&input_filter), sizeof(input_filter));
			os.write(reinterpret_cast<const char*>(&keyboard_in_emu), sizeof(keyboard_in_emu));
			os.write(reinterpret_cast<const char*>(&keyboard_out_emu), sizeof(keyboard_out_emu));
			os.write(reinterpret_cast<const char*>(&keyboard_ready_emu), sizeof(keyboard_ready_emu));
		}
		void LoadState(std::istream& is) override {
			is.read(reinterpret_cast<char*>(&keyboard_out), sizeof(keyboard_out));
			is.read(reinterpret_cast<char*>(&keyboard_out_mask), sizeof(keyboard_out_mask));
			is.read(reinterpret_cast<char*>(&keyboard_in), sizeof(keyboard_in));
			is.read(reinterpret_cast<char*>(&input_mode), sizeof(input_mode));
			is.read(reinterpret_cast<char*>(&input_filter), sizeof(input_filter));
			is.read(reinterpret_cast<char*>(&keyboard_in_emu), sizeof(keyboard_in_emu));
			is.read(reinterpret_cast<char*>(&keyboard_out_emu), sizeof(keyboard_out_emu));
			is.read(reinterpret_cast<char*>(&keyboard_ready_emu), sizeof(keyboard_ready_emu));
		}

		// 通过 IKeyboardAutomation 继承
		void Key(int ki, int ko, bool pressed) override {
			if (ki < 0 || ki >= EPS_KBD_COL_COUNT || ko < 0 || ko >= EPS_KBD_ROW_COUNT)
				return;
			uint8_t ki_bit = (uint8_t)(1u << ki);
			uint16_t ko_bit = (uint16_t)(1u << ko);
			for (auto& button : buttons) {
				if (button.type == Button::BT_BUTTON &&
					button.ki_bit == ki_bit && button.ko_bit == ko_bit) {
					if (pressed) {
						PressButton(button, false, -1);
					} else {
						if (TryReleaseButton(button)) {
							if (real_hardware) RecalculateGhost();
							else RecalculateEmuInput();
						}
					}
					return;
				}
			}
		}
		void PressCode(uint8_t code, bool pressed) override {
			ApplyKey(code, pressed, false, 0, false);
		}
		void ApplyKey(uint8_t code, bool down, bool latch, std::int64_t owner, bool matchOwner) override {
			const std::lock_guard lock(emulator.access_mx);
			auto* button = FindButton(code);
			if (!button) return;
			if (down) PressButton(*button, latch, owner);
			else if ((!matchOwner || button->pressingFingerId == owner) && TryReleaseButton(*button)) {
				if (real_hardware) RecalculateGhost();
				else RecalculateEmuInput();
			}
		}
		CalculatorKeyState StateOf(uint8_t code) const override {
			const std::lock_guard lock(emulator.access_mx);
			const auto* button = FindButton(code);
			return button ? CalculatorKeyState{true, button->pressed, button->stuck, button->pressingFingerId} : CalculatorKeyState{};
		}
		std::optional<bool> Diagnostics() const override {
			const std::lock_guard lock(emulator.access_mx);
			const auto id = emulator.hardware_id;
			if (IsEpsFamily(id) || id == HW_TI_MULTI_VIEW ||
				(id == HW_TI_MATH_PRINT && !emulator.ModelDefinition.real_hardware))
				return std::nullopt;
			return emulator.chipset.tiDiagMode;
		}
		bool SetDiagnostics(bool enabled) override {
			const std::lock_guard lock(emulator.access_mx);
			auto current = Diagnostics();
			if (!current) return false;
			if (*current != enabled) {
				emulator.chipset.tiDiagMode = enabled;
				if (emulator.hardware_id == HW_TI_MATH_PRINT) emulator.chipset.tiKey = 0xfe;
				logger::Debug("Keyboard","Factory test/TI diagnostic status: %d",enabled);
			}
			return true;
		}

	private:
		const Button* FindButton(uint8_t code) const {
			const int slot = ButtonSlotForCode(code, emulator.hardware_id);
			if (slot < 0 || slot >= static_cast<int>(std::size(buttons))) return nullptr;
			const auto& button = buttons[slot];
			return button.type != Button::BT_NONE && button.code == code ? &button : nullptr;
		}
		Button* FindButton(uint8_t code) {
			return const_cast<Button*>(std::as_const(*this).FindButton(code));
		}
	};
	void Keyboard::HostTick(std::uint64_t now) {
		for (size_t index = 0; index < std::size(buttons); ++index)
			if (buttons[index].releaseAt && now >= buttons[index].releaseAt)
				ExecuteDelayedRelease(index);
	}

	void Keyboard::ExecuteDelayedRelease(size_t button_index) {
		if (button_index >= std::size(buttons)) return;
		auto& button = buttons[button_index];
		button.releaseAt = 0;
		if (button.pressed && !button.stuck) {
			button.pressed = false;
			button.pressingFingerId = -1;
			SetCoreButtonState(button, false);
			if (real_hardware) {
				RecalculateGhost();
			}
			else {
				RecalculateEmuInput();
			}
		}
	}

	bool Keyboard::TryReleaseButton(Button& button, bool immediately) {
		if (!button.pressed || button.stuck) return false;

		uint32_t now = static_cast<uint32_t>(platform::Milliseconds());
		uint32_t elapsed = now - button.pressTime;
		const uint32_t min_press_ms = MinimumPressDuration(emulator.hardware_id);
        // All hosts use the existing per-contact hardware minimum, never
        // a serial inter-key delay. Presses/other releases are not blocked.
        // Explicit native lifecycle ReleaseAll still clears contacts at once.
		if (!immediately && elapsed < min_press_ms) {
			if (!button.releaseAt) button.releaseAt = platform::Milliseconds() + min_press_ms - elapsed;
			return false;
		}
		button.releaseAt = 0;

		// Immediately release
		button.pressed = false;
		button.pressingFingerId = -1;
		SetCoreButtonState(button, false);
		return true; // Indicates it was immediately released
	}

	void Keyboard::SetCoreButtonState(Button& button, bool pressed) {
		if (emulator.hardware_id == HW_TI_MATH_PRINT && real_hardware &&
			button.code == 0x29 && pressed && (keyboard_out & 1)) {
			// EXI0 checks the self-test key sequence before the matrix scan.
			// A new ON press must produce that edge even when KO0 is high.
			if (auto* ports = emulator.chipset.QueryInterface<IPortProvider>())
				ports->SetPortInput(0, 0x20, 0x20);
			return;
		}
		if (auto* core = emulator.chipset.t4x) {
			if (button.type == Button::BT_BUTTON)
				core->Key(button.code == 45 ? 0 : button.code, pressed);
			return;
		}
		if (!IsEpsFamily(emulator.hardware_id) || !emulator.chipset.epscpu)
			return;
		if (button.type == Button::BT_POWER) {
			if (pressed) {
				emulator.chipset.epscpu->OnDown();
			}
			else {
				emulator.chipset.epscpu->OnUp();
			}
			return;
		}
		if (button.type != Button::BT_BUTTON)
			return;
		const int matrix_index = EpsMatrixIndexForButtonCode(button.code);
		if (matrix_index < 0)
			return;
		if (pressed)
			emulator.chipset.epscpu->KeyDown(static_cast<uint8_t>(matrix_index));
		else
			emulator.chipset.epscpu->KeyUp(static_cast<uint8_t>(matrix_index));
	}

	void Keyboard::Initialise() {

		/*
		 * When real_hardware is false, the program should emulate the behavior of the
		 * calculator emulator provided by Casio, which has different keyboard input
		 * interface.
		 */
		real_hardware = emulator.ModelDefinition.real_hardware;

		clock_type = CLOCK_UNDEFINED;
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			auto pp = emulator.chipset.QueryInterface<IPortProvider>();
			if (!pp)
				return;
			pp->SetPortOutputCallback(3, [&](uint8_t new_output) {
				keyboard_out = new_output;
				RecalculateKI();
			});
			pp->SetPortInput(0, 0, 0x20);
			pp->SetPortInput(4, 0, 0xff);
			goto init_kbd;
		}
		if (IsEpsFamily(emulator.hardware_id) || emulator.hardware_id == HW_TI_MULTI_VIEW) {
			clock_type = CLOCK_STOPPED;
			goto init_kbd;
		}
		region_ki.Setup(0xF040, 1, "Keyboard/KI", this,
			[](MMURegion* region, size_t) {
				auto* keyboard = static_cast<Keyboard*>(region->userdata);
				// Overlay KI3/KI4 without overwriting the live matrix or saved input.
				return keyboard->emulator.chipset.tiDiagMode ? uint8_t{0xe7} : keyboard->keyboard_in;
			},
			[](MMURegion* region, size_t, uint8_t data) {
#ifdef CASIOEMU_ENABLE_KEYBOARD_KI_WRITE
				Keyboard* keyboard = ((Keyboard*)region->userdata);
				keyboard->keyboard_in_override = data;
				keyboard->RecalculateKI();
#endif
			},
			emulator);

		region_input_mode.Setup(
			0xF041, 1, "Keyboard/InputMode", this, [](MMURegion* region, size_t) {
			Keyboard *keyboard = ((Keyboard *)region->userdata);
			return (uint8_t)keyboard->input_mode; }, [](MMURegion* region, size_t, uint8_t data) {
			Keyboard *keyboard = ((Keyboard *)region->userdata);
			keyboard->input_mode = data;
			keyboard->RecalculateKI(); }, emulator);

		region_input_filter.Setup(0xF042, 1, "Keyboard/InputFilter", &input_filter, MMURegion::DefaultRead<uint8_t>, MMURegion::DefaultWrite<uint8_t>, emulator);
		if (emulator.hardware_id == HW_FX_5800P || emulator.ModelDefinition.legacy_ko) {
			region_ko.Setup(
				0xF044, 1, "Keyboard/KO", this,
				[](MMURegion* region, size_t offset) {
					offset -= region->base;
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					return (uint8_t)(keyboard->keyboard_out ^ 0xFF);
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					keyboard->keyboard_out = 0xFF ^ data;
					keyboard->RecalculateKI();
				},
				emulator);
		}
		else {
			region_ko_mask.Setup(
				0xF044, 2, "Keyboard/KOMask", this,
				[](MMURegion* region, size_t offset) {
					offset -= region->base;
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					return (uint8_t)((keyboard->keyboard_out_mask & 0x03FF) >> (offset * 8));
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					offset -= region->base;
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					keyboard->keyboard_out_mask &= ~(((uint16_t)0xFF) << (offset * 8));
					keyboard->keyboard_out_mask |= ((uint16_t)data) << (offset * 8);
					keyboard->keyboard_out_mask &= 0x03FF;
					if (!offset)
						keyboard->RecalculateKI();
				},
				emulator);

			region_ko.Setup(
				0xF046, 2, "Keyboard/KO", this,
				[](MMURegion* region, size_t offset) {
					offset -= region->base;
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					return (uint8_t)((keyboard->keyboard_out & 0x83FF) >> (offset * 8));
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					offset -= region->base;
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					keyboard->keyboard_out &= ~(((uint16_t)0xFF) << (offset * 8));
					keyboard->keyboard_out |= ((uint16_t)data) << (offset * 8);
					keyboard->keyboard_out &= 0x83FF;
					if (!offset)
						keyboard->RecalculateKI();
				},
				emulator);
		}
		if (!real_hardware) {
			keyboard_pd_emu = emulator.ModelDefinition.pd_value;
			keyboard_ready_emu = 1;
			emu_ki_readcount = 0;
			emu_ko_readcount = 0;
			int offset = emulator.hardware_id == HW_ES_PLUS || emulator.hardware_id == HW_SOLARII ? 0 : emulator.hardware_id == HW_CLASSWIZ ? 0x40000
																									  : 0x80000;
			size_t rse = emulator.hardware_id == HW_SOLARII ? 0xE800 : 0x8E00;
			size_t ki = emulator.hardware_id == HW_SOLARII ? 0xE801 : 0x8E01;
			size_t ko = emulator.hardware_id == HW_SOLARII ? 0xE802 : 0x8E02;
			if (emulator.ModelDefinition.is_sample_rom) {
				rse += 7;
				ki += 4;
				ko += 6;
			}
			region_ready_emu.Setup(
				offset + rse, 1, "Keyboard/ReadyStatusEmulator", this,
				[](MMURegion* region, size_t offset) {
					Keyboard* keyboard = (Keyboard*)region->userdata;
					if (keyboard->keyboard_ready_emu == 8 || keyboard->keyboard_ready_emu == 2) {
						uint8_t emu_ki = keyboard->keyboard_in_emu;
						uint8_t emu_ko = keyboard->keyboard_out_emu;
						// if (++keyboard->emu_ki_readcount > 1)
						//	keyboard->keyboard_in_emu = 0;
						// if (++keyboard->emu_ko_readcount > 1)
						//	keyboard->keyboard_out_emu = 0;
						if (emu_ki == 4 && emu_ko == 16)
							return (uint8_t)1;
						else
							return (uint8_t)0;
					}
					return keyboard->keyboard_ready_emu;
				},
				[](MMURegion* region, size_t offset, uint8_t data) {
					((Keyboard*)region->userdata)->keyboard_ready_emu = data;
				},
				emulator);
			region_ki_emu.Setup(
				offset + ki, 1, "Keyboard/KIEmulator", this,
				[](MMURegion* region, size_t offset) {
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					keyboard->emu_ki_readcount++;
					uint8_t value = keyboard->keyboard_in_emu;
					if (keyboard->emu_ki_readcount > 1)
						keyboard->keyboard_in_emu = 0;
					return value;
				},
				MMURegion::IgnoreWrite, emulator);
			region_ko_emu.Setup(
				offset + ko, 1, "Keyboard/KOEmulator", this,
				[](MMURegion* region, size_t offset) {
					Keyboard* keyboard = ((Keyboard*)region->userdata);
					keyboard->emu_ko_readcount++;
					uint8_t value = keyboard->keyboard_out_emu;
					if (keyboard->emu_ko_readcount > 1)
						keyboard->keyboard_out_emu = 0;
					return value;
				},
				MMURegion::IgnoreWrite, emulator);
		}
		if (emulator.hardware_id == HW_CLASSWIZ_II) {
			region_pd_emu.Setup(0xF058, 1, "Keyboard/PdValue", &emulator.ModelDefinition.pd_value, MMURegion::DefaultRead<uint8_t>, MMURegion::IgnoreWrite, emulator);
		}
		else if (emulator.hardware_id == HW_ES_PLUS || emulator.hardware_id == HW_CLASSWIZ || emulator.hardware_id == HW_FX_5800P || emulator.hardware_id == HW_SOLARII) {
			region_pd_emu.Setup(0xF050, 1, "Keyboard/PdValue", &emulator.ModelDefinition.pd_value, MMURegion::DefaultRead<uint8_t>, MMURegion::IgnoreWrite, emulator);
		}

	init_kbd: {
		for (auto& button : buttons)
			button = {};

		for (auto& btn : emulator.ModelDefinition.buttons) {
			uint8_t code = btn.kiko;
			const int button_slot = ButtonSlotForCode(code, emulator.hardware_id);
			if (button_slot < 0 || button_slot >= static_cast<int>(std::size(buttons)))
				PANIC("button index doesn't fit keyboard slots\n");
			const size_t button_ix = static_cast<size_t>(button_slot);
			Button& button = buttons[button_ix];
			button = {};

			if (code == BUTTON_KIKO_POWER)
				button.type = Button::BT_POWER;
			else if (code == BUTTON_KIKO_RESET)
				button.type = Button::BT_RESET;
			else
				button.type = Button::BT_BUTTON;
			button.code = code;
			if (emulator.hardware_id == HW_TI_MATH_PRINT) {
				int kimap[] = {7, 0, 1, 2, 3, 4, 5, 6};
				auto ki = kimap[btn.kiko & 7];
				auto ko = (btn.kiko >> 3);
				if (ki == 7 && ko > 0) {
					ko -= 1;
				}
				button.ki_bit = 1 << ki;
				button.ko_bit = 1 << ko;
			}
			else {
				button.ko_bit = (uint16_t)(1u << ((code >> 4) & 0xF));
				button.ki_bit = (uint8_t)(1u << (code & 0xF));
			}
		}
	}
	}

	void Keyboard::Reset() {
		p0 = false;
		p1 = false;
		p146 = false;
		input_mode = 0;
		keyboard_out = 0;
		keyboard_out_mask = 0;
		keyboard_in_last = 0xFF;
		input_filter_last = 0;

		if (IsEpsFamily(emulator.hardware_id) || emulator.hardware_id == HW_TI_MULTI_VIEW) {
			// A RESET contact releases the physical keyboard.  Keep the UI
			// state in sync with the core, including right-click latches.
			for (auto& button : buttons) {
				button.pressed = false;
				button.stuck = false;
				button.pressingFingerId = -1;
				button.releaseAt = 0;
			}
		}

		if (!real_hardware) {
			keyboard_in_emu = 0;
			emu_ki_readcount = 0;
			keyboard_out_emu = 0;
			emu_ko_readcount = 0;
		}

		if (!IsEpsFamily(emulator.hardware_id) && emulator.hardware_id != HW_TI_MULTI_VIEW)
			RecalculateGhost();
	}

	void Keyboard::Tick() {
		if (emulator.ModelDefinition.hardware_id == HW_TI_MULTI_VIEW || emulator.ModelDefinition.hardware_id == HW_TI_MATH_PRINT ||
			IsEpsFamily(emulator.ModelDefinition.hardware_id)) {
			return;
		}
		if (emulator.chipset.tiDiagMode) return;
		if (keyboard_in_override) {
			keyboard_in = keyboard_in_override;
			return;
		}
		if (!real_hardware) {
			if (keyboard_ready_emu > 1)
				emulator.chipset.MaskableInterrupts[EXI0INT].TryRaise();
			return;
		}
		switch (emulator.chipset.data_EXICON & 0x03) {
		case 0:
			input_filter_last &= input_filter;
			if (keyboard_in_last & input_filter_last & ~(keyboard_in & input_filter_last))
				emulator.chipset.MaskableInterrupts[EXI0INT].TryRaise();
			break;
		case 1:
			input_filter_last &= input_filter;
			if (keyboard_in & input_filter_last & ~(keyboard_in_last & input_filter_last))
				emulator.chipset.MaskableInterrupts[EXI0INT].TryRaise();
			break;
		case 2:
			if (input_filter & keyboard_in)
				emulator.chipset.MaskableInterrupts[EXI0INT].TryRaise();
			break;
		case 3:
			if (input_filter & ~keyboard_in)
				emulator.chipset.MaskableInterrupts[EXI0INT].TryRaise();
			break;
		default:
			break;
		}
		input_filter_last = input_filter;
		keyboard_in_last = keyboard_in;
	}

	void Keyboard::RecalculateEmuInput() {
		if (real_hardware)
			return; // This function is only for emulated input path

		uint8_t current_keyboard_in_emu = 0;
		uint8_t current_keyboard_out_emu = 0;
		bool first_pressed_button_found = false;

		for (const auto& button : buttons) {
			if (button.type == Button::BT_BUTTON && button.pressed) {
				current_keyboard_in_emu |= button.ki_bit; // OR all pressed KI bits together

				if (!first_pressed_button_found) {
					// For KO, the original emulator behavior was "Report an arbitrary pressed key."
					// This implies only one KO line might be considered active for the emulated CPU.
					// If multiple KO lines can truly be active and sensed by the CPU, this should be ORed.
					// Sticking to one KO line active based on the first found pressed button:
					current_keyboard_out_emu = button.ko_bit;
					first_pressed_button_found = true;
				}
			}
		}

		if (first_pressed_button_found) {
			keyboard_in_emu = current_keyboard_in_emu;
			keyboard_out_emu = current_keyboard_out_emu;
			emu_ki_readcount = emu_ko_readcount = 0;
			if (EXI0INT < emulator.chipset.EffectiveMICount) {
				emulator.chipset.MaskableInterrupts[EXI0INT].TryRaise();
			}
		}
		else {
			keyboard_in_emu = 0;
			keyboard_out_emu = 0;
		}
		// Update has_input based on whether any button is pressed (for any input type)
		has_input = (keyboard_in_emu != 0);
	}

	void Keyboard::PressButton(Button& button, bool stick, std::int64_t fingerId) {
#ifndef __EMSCRIPTEN__
        // A new native press after a short, already released contact is a
        // new edge, even before its previous per-contact hold has expired.
        // Finish only that contact; never delay or merge other keys.
        if(emulator.headless && !stick && button.releaseAt && button.pressed && !button.stuck)
            ExecuteDelayedRelease(static_cast<size_t>(&button-std::data(buttons)));
#endif
		button.pressTime = static_cast<uint32_t>(platform::Milliseconds());
		button.releaseAt = 0;

		// Prevent a button from being simultaneously claimed by two different fingers.
		if (fingerId != -1 && button.pressed && button.pressingFingerId != -1 && button.pressingFingerId != fingerId) {
			// SDL_Log("Button %02X already pressed by finger %lld, ignoring press from finger %lld", button.code, button.pressingFingerId, fingerId);
			return;
		}
		// If same finger presses again, and it's not a stick operation, it's likely a redundant event.
		if (fingerId != -1 && button.pressed && button.pressingFingerId == fingerId && !stick && !button.stuck) {
			// SDL_Log("Button %02X already pressed by same finger %lld, not sticking.",button.code, fingerId);
			return;
		}

		bool old_pressed_state = button.pressed;
		std::int64_t old_finger_id = button.pressingFingerId; // Could be -1 if not finger-pressed

		button.pressed = true; // Assume it will be pressed by this action

		if (stick) {
			// If this finger is already pressing this button and it's stuck, then this stick press unsticks it.
			if (button.stuck && button.pressingFingerId == fingerId && fingerId != -1) {
				button.stuck = false;
				button.pressed = false; // Unsticking also unpresses it from this finger's action
				button.pressingFingerId = -1;
				button.releaseAt = 0;
			}
			// If trying to stick with mouse/key (fingerId == -1) and it's stuck (possibly by a finger), unstick it.
			else if (button.stuck && fingerId == -1) {
				button.stuck = false;
				button.pressed = false;
				button.pressingFingerId = -1;
				button.releaseAt = 0;
			}
			// Otherwise, if it's not stuck, or stuck by a *different* finger (which this press shouldn't override for stuck state),
			// this action makes it (or keeps it) stuck with the current fingerId (or generic if fingerId is -1).
			else if (!button.stuck) {
				button.stuck = true;
				button.pressed = true;				// Sticking implies pressing
				button.pressingFingerId = fingerId; // Can be -1 for mouse/key stick
			}
			else {
				// It's already stuck, but by a different finger. This new press (stick or not)
				// will now also be associated with this fingerId if it's a finger.
				// The button remains stuck.
				if (fingerId != -1)
					button.pressingFingerId = fingerId;
				// if fingerId is -1 (mouse/key), and it's already stuck by a finger, the mouse/key press is also on it.
				// No change to stuck state if already stuck. pressingFingerId might change to this new finger.
			}
		}
		else {									// Not a stick press
			button.stuck = false;				// A normal press always unsticks the button.
			button.pressingFingerId = fingerId; // Assign current finger, or -1 for mouse/key
		}

		if (button.type == Button::BT_RESET) {
			if (button.pressed && !old_pressed_state) {
				// A physical RESET clears the EPS keyboard peripheral, but matrix
				// contacts held by the user remain electrically closed.  Snapshot
				// them before reset and restore them without generating fresh key
				// edges so reset-vector key-combination checks can observe them.
				const bool reset_stuck = button.stuck;
				const std::int64_t reset_finger_id = button.pressingFingerId;
				if (IsEpsFamily(emulator.hardware_id) && emulator.chipset.epscpu) {
					const bool was_paused = emulator.GetPaused();
					emulator.SetPaused(true);
					std::vector<uint8_t> held_matrix_indices;
					for (const auto& held_button : buttons) {
						if (!held_button.pressed || held_button.type != Button::BT_BUTTON)
							continue;
						const int matrix_index = EpsMatrixIndexForButtonCode(held_button.code);
						if (matrix_index >= 0)
							held_matrix_indices.push_back(static_cast<uint8_t>(matrix_index));
					}
					emulator.chipset.epscpu->ClearRamAndReset();
					for (const uint8_t matrix_index : held_matrix_indices)
						emulator.chipset.epscpu->RestoreKeyDown(matrix_index);
					emulator.SetPaused(was_paused);
				}
				else
					emulator.chipset.Reset();
				// Restore only the RESET UI state; held matrix-button UI state was
				// never cleared by the EPS core reset.
				button.pressed = true;
				button.stuck = reset_stuck;
				button.pressingFingerId = reset_finger_id;
			}
			return;
		}

		if (button.type == Button::BT_POWER && EpsPowerKeyResetsCpu(emulator.hardware_id)) {
			if (button.pressed && !old_pressed_state) {
				ResetEpsCpuForPowerButton(button);
			}
			return;
		}

		if (button.type == Button::BT_POWER && button.pressed && !old_pressed_state &&
			!IsEpsFamily(emulator.hardware_id)) {
			if (!(emulator.hardware_id == HW_CLASSWIZ && (emulator.chipset.data_FCON & 0x03) == 0x03)) {
				emulator.chipset.Reset();
			}
			else {
				// printf("[Keyboard][Info] RESETB is BLOCKED.Press Ctrl+F11 to reset.\n");
			}
		}
		if (button.type == Button::BT_BUTTON) {
			if (emulator.hardware_id == HW_TI_MATH_PRINT) {
				emulator.chipset.tiKey = button.code;
			}
			// printf("[Keyboard][Info] KI: %d, KO: %d for button %02X\n", (int)(log(button.ki_bit) / log(2)), (int)(log(button.ko_bit) / log(2)), button.code);
		}

		bool state_effectively_changed = (old_pressed_state != button.pressed) || (button.pressed && old_finger_id != button.pressingFingerId);
		if (old_pressed_state != button.pressed) {
			SetCoreButtonState(button, button.pressed);
		}

		if (button.type == Button::BT_BUTTON && state_effectively_changed) {
			if (button.pressed) { // Vibrate only if it results in a pressed state
				if (emulator.vibration) emulator.vibration(100);
			}
			if (!IsEpsFamily(emulator.hardware_id) && emulator.hardware_id != HW_TI_MULTI_VIEW) {
				if (real_hardware) {
					RecalculateGhost(); // This internally calls RecalculateKI
				}
				else {
					RecalculateEmuInput();
				}
			}
		}
	}

	void Keyboard::ResetEpsCpuForPowerButton(Button& button) {
		const bool was_paused = emulator.GetPaused();
		emulator.SetPaused(true);
		const bool power_stuck = button.stuck;
		const std::int64_t power_finger_id = button.pressingFingerId;
		struct HeldButton {
			size_t index;
			bool stuck;
			std::int64_t finger_id;
		};
		std::vector<HeldButton> held_buttons;
		for (size_t index = 0; index < std::size(buttons); ++index) {
			if (buttons[index].pressed && buttons[index].type == Button::BT_BUTTON)
				held_buttons.push_back({index, buttons[index].stuck,
					buttons[index].pressingFingerId});
		}
		emulator.chipset.Reset();
		button.pressed = true;
		button.stuck = power_stuck;
		button.pressingFingerId = power_finger_id;
		for (const auto& held : held_buttons) {
			auto& restored = buttons[held.index];
			restored.pressed = true;
			restored.stuck = held.stuck;
			restored.pressingFingerId = held.finger_id;
			const int matrix_index = EpsMatrixIndexForButtonCode(restored.code);
			if (matrix_index >= 0)
				emulator.chipset.epscpu->RestoreKeyDown(static_cast<uint8_t>(matrix_index));
		}
		emulator.SetPaused(was_paused);
	}

	void Keyboard::StartInject() {
	}

	void Keyboard::StoreKeyLog() {
	}

	void Keyboard::RecalculateGhost() { // This is for real_hardware=true path
		if (IsEpsFamily(emulator.hardware_id))
			return;
		struct KOColumn {
			uint8_t connections;
			uint8_t KIRows;
			bool seen;
		} columns[8];

		has_input = 0; // Recalculate has_input based on currently pressed buttons
		if (emulator.hardware_id == HW_FX_5800P) {
			for (const auto& button : buttons) // Iterate const
				if (button.type == Button::BT_BUTTON && button.pressed && button.ki_bit)
					has_input |= button.ki_bit;
		}
		else {
			for (const auto& button : buttons) // Iterate const
				if (button.type == Button::BT_BUTTON && button.pressed && button.ki_bit & input_filter)
					has_input |= button.ki_bit;
		}

		for (size_t cx = 0; cx != 8; ++cx) {
			columns[cx].seen = false;
			columns[cx].connections = 0;
			columns[cx].KIRows = 0;
			for (size_t rx = 0; rx != 8; ++rx) {
				const Button& button = buttons[cx * 8 + rx]; // Iterate const
				if (button.type == Button::BT_BUTTON && button.pressed) {
					columns[cx].KIRows |= 1 << rx;
					for (size_t ax = 0; ax != 8; ++ax) {
						const Button& sibling = buttons[ax * 8 + rx]; // Iterate const
						if (sibling.type == Button::BT_BUTTON && sibling.pressed)
							columns[cx].connections |= 1 << ax;
					}
				}
			}
		}

		for (size_t gx = 0; gx != 8; ++gx) {
			ki_ghost[gx] = 0;
		}

		for (size_t cx = 0; cx != 8; ++cx) {
			if (!columns[cx].seen) {
				uint8_t to_visit = 1 << cx;
				uint8_t ghost_mask = 1 << cx;
				columns[cx].seen = true;

				while (to_visit) {
					uint8_t new_to_visit = 0;
					for (size_t vx = 0; vx != 8; ++vx) {
						if (to_visit & (1 << vx)) {
							for (size_t sx = 0; sx != 8; ++sx) {
								if (columns[vx].connections & (1 << sx) && !columns[sx].seen) {
									new_to_visit |= 1 << sx;
									ghost_mask |= 1 << sx;
									columns[cx].KIRows |= columns[sx].KIRows;
									columns[sx].seen = true;
								}
							}
						}
					}
					to_visit = new_to_visit;
				}

				for (size_t gx = 0; gx != 8; ++gx) {
					if (ghost_mask & (1 << gx))
						keyboard_ghost[gx] = ghost_mask;
					if (columns[cx].KIRows & (1 << gx))
						ki_ghost[gx] = columns[cx].KIRows;
				}
			}
		}
		RecalculateKI(); // Recalculate physical KI lines based on all current presses
	}

	void Keyboard::RecalculateKI() { // This is for real_hardware=true path
		if (emulator.hardware_id == HW_TI_MATH_PRINT) {
			auto pp = emulator.chipset.QueryInterface<IPortProvider>();
			if (!pp)
				return;
			auto is_on_pressed = false;
			keyboard_in = 0;
			for (const auto& button : buttons) { // Iterate const
				if (button.code == 0x29) {
					// Held ON participates in the matrix while KO0 is high,
					// and uses the wake input while KO0 is low.
					if (button.pressed)
						is_on_pressed = !(keyboard_out & 1);
				}
				if (button.type == Button::BT_BUTTON && button.pressed && button.ko_bit & keyboard_out)
					keyboard_in |= button.ki_bit;
			}
			pp->SetPortInput(0, is_on_pressed ? 0x20 : 0, 0x20);
			pp->SetPortInput(4, keyboard_in, 0xff);
			return;
		}
		if (keyboard_in_override) {
			keyboard_in = keyboard_in_override;
			return;
		}
		if (emulator.hardware_id == HW_FX_5800P || emulator.ModelDefinition.legacy_ko) {
			keyboard_in = 0xFF;
			for (const auto& button : buttons) { // Iterate const
				if (button.type == Button::BT_BUTTON && button.pressed && button.ko_bit & keyboard_out)
					keyboard_in &= ~button.ki_bit;
			}
			return;
		}
		uint8_t keyboard_out_ghosted = 0;
		uint8_t ki_pulled_up = 0;
		for (size_t ix = 0; ix != 7; ++ix)
			if (keyboard_out & ~keyboard_out_mask & (1 << ix))
				keyboard_out_ghosted |= keyboard_ghost[ix];

		keyboard_in = ~input_mode;
		for (const auto& button : buttons) { // Iterate const
			if (button.type == Button::BT_BUTTON && button.pressed && button.ko_bit & keyboard_out_ghosted)
				keyboard_in &= ~button.ki_bit;
		}
		for (size_t ix = 0; ix != 8; ++ix)
			if (keyboard_in & (1 << ix))
				ki_pulled_up |= ki_ghost[ix];

		for (const auto& button : buttons) { // Iterate const
			if (button.type == Button::BT_BUTTON && button.pressed && button.ki_bit & input_mode & ki_pulled_up)
				keyboard_in |= button.ki_bit;
		}
		if (emulator.hardware_id != HW_TI_MATH_PRINT) {
			if (keyboard_out & ~keyboard_out_mask & (1 << 7) && p0)
				keyboard_in &= 0x7F;
			if (keyboard_out & ~keyboard_out_mask & (1 << 8) && p1)
				keyboard_in &= 0x7F;
			if (keyboard_out & ~keyboard_out_mask & (1 << 9) && p146)
				keyboard_in &= 0x7F;
		}
	}

	void Keyboard::ReleaseAll() {
		bool had_effect = false;
		// SDL_Log("Release All called!");
		for (auto& button : buttons) {
			// Release a button if it's pressed AND NOT stuck.
			// If it's stuck, ReleaseAll() does not unstick it. Stuck buttons need a specific stick-press to toggle.
			if (button.pressed && !button.stuck) {
				#ifdef __EMSCRIPTEN__
                const bool immediately=false;
#else
                const bool immediately=emulator.headless;
#endif
                if (TryReleaseButton(button,immediately)) {
					if (button.type == Button::BT_BUTTON) {
						had_effect = true;
					}
				}
			}
			else if (button.stuck && button.pressingFingerId != -1) {
				// If it's stuck AND a finger was last associated with it (e.g. finger held it down while it got stuck),
				// clear the finger ID as that finger is no longer "actively" pressing it due to ReleaseAll.
				// The button remains pressed because it's stuck.
				// button.pressingFingerId = -1; // Or some other generic "stuck" marker
			}
		}

		if (had_effect) {
			if (real_hardware) {
				RecalculateGhost(); // This calls RecalculateKI
			}
			else {
				RecalculateEmuInput();
			}
		}
	}
	Peripheral* CreateKeyboard(Emulator& emu) {
		return new Keyboard(emu);
	}
} // namespace casioemu
