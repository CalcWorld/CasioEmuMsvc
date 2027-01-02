#include "Models/ModelExtraKeys.hpp"
#include "Server/DebugCommand.hpp"
#include "Server/Subscriptions.hpp"
#include "Models/ModelLibrary.hpp"
#include "Ext/3rd_licenses.h"
#include "API/NativeSession.hpp"
#include "Peripheral/LcdSettings.hpp"
#include "Platform/Clock.hpp"
#include <unordered_map>
#include "API/DebugHardware.hpp"
#include "Chipset/CPU.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/MMU.hpp"
#include "Chipset/ePSCpu.h"
#include "Emulator.hpp"
#include "ModelInfo.h"
#include "Models.h"
#include "Peripheral/Keyboard.hpp"
#include "Peripheral/BatteryBackedRAM.hpp"
#include "Peripheral/Screen.hpp"
#include "Romu.h"
#include "Snapshot.h"

#include <emscripten.h>

#include <cmath>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>
#include <unistd.h>

#include "Core/RuntimeState.hpp"

namespace {
	constexpr const char* kCoreDir = "/tmp/casioemu_core";
	constexpr const char* kRomPath = "/tmp/casioemu_core/rom.bin";
	constexpr const char* kFlashPath = "/tmp/casioemu_core/flash.bin";

	std::unique_ptr<casioemu::NativeSession> session;
	struct Channel {
		casioemu::Subscriptions streams;
		std::vector<uint8_t> pixels, status;
		std::set<int> keys;
		uint64_t reset = 0, revision = 0;
		bool paused = false;
	};
	std::unordered_map<unsigned, Channel> channels;
	casioemu::IScreenFrameProvider *g_screen_provider = nullptr;
	std::set<int> held;
	uint64_t seq = 0, resetId = 0;
	struct {
		using Json = nlohmann::json;
		Json tabs() { return Json::array(); }
		Json action(const Json &, const Json &) { return nullptr; }
		Json sample(const Json &, const Json &, uint64_t) { return nullptr; }
	} noPlugins;
	casioemu::Emulator *g_emulator = nullptr;
	void closeSession() {
		g_emulator = nullptr;
		g_screen_provider = nullptr;
		session.reset();
		channels.clear();
		held.clear();
		seq = resetId = 0;
	}
	void loadSession(const casioemu::ModelInfo &model, const std::string &path, casioemu::Emulator::Storage storage) {
		session = std::make_unique<casioemu::NativeSession>(model, path, nullptr, storage);
		g_emulator = &session->emulator();
	}
	std::unordered_map<int, std::uint8_t> g_sdl_keymap;
	uint32_t g_cpu_time = 0;

	bool g_main_loop_running = false;
	std::vector<uint8_t> g_frame_rgba;
	std::vector<uint8_t> g_source_frame_rgba;
	std::vector<uint8_t> g_status_alpha;
	std::vector<casioemu::StatusIndicatorInfo> g_web_status_indicators;
	struct WebEpsConfig {
		int port_b_mask = 0;
		int port_b_value = 0;
		int port_c_mask = 0;
		int port_c_value = 0;
		int cycles_per_second = 0;
		int timer1_source_hz = 0;
		int timer_cycle_divisor = 0;
		bool ice_timer_scheduling = false;
	};
	WebEpsConfig g_web_eps_config;
	int g_web_ti_dram_banks = 8;
	std::vector<uint8_t> g_snapshot_buffer;
	bool g_qr_active = false;
	int g_qr_version = 0;
	uint64_t g_qr_revision = 0;
	std::string g_qr_data;
	int g_frame_width = 0;
	int g_frame_height = 0;
	uint8_t g_display_r = 0;
	uint8_t g_display_g = 0;
	uint8_t g_display_b = 0;
	std::string g_model_id = "unknown";
	std::string g_model_dir = "/persist/unknown";
	void PumpEmulationClock() {
		if (!g_emulator || !g_emulator->Running())
			return;
		const uint64_t now = casioemu::platform::Milliseconds();
		const bool paused = session->paused();
		session->pump(now);
		if (!paused && session->paused())
			session->tools.stopped();
		session->tools.finishBatch();
		g_cpu_time = static_cast<uint32_t>(casioemu::platform::Milliseconds());
	}

	void CoreFrame() { PumpEmulationClock(); }

	void ResetClock() {
		g_cpu_time = static_cast<uint32_t>(casioemu::platform::Milliseconds());
	}

	void RefreshScreenProvider() {
		g_screen_provider = nullptr;
		if (!g_emulator) return;
		g_screen_provider = g_emulator->chipset.QueryInterface<casioemu::IScreenFrameProvider>();
		if (g_screen_provider) {
			g_frame_width = g_screen_provider->GetFrameWidth();
			g_frame_height = g_screen_provider->GetFrameHeight();
			g_frame_rgba.resize(static_cast<size_t>(g_frame_width) * static_cast<size_t>(g_frame_height) * 4);
			g_source_frame_rgba.resize(static_cast<size_t>(g_frame_width) * static_cast<size_t>(g_frame_height) * 4);
			g_status_alpha.resize(static_cast<size_t>(std::max(0, g_screen_provider->GetStatusAlphaCount())));
		}
		else {
			g_frame_width = 0;
			g_frame_height = 0;
			g_frame_rgba.clear();
			g_source_frame_rgba.clear();
			g_status_alpha.clear();
		}
	}

	void StopMainLoop() {
		if (g_main_loop_running) {
			emscripten_cancel_main_loop();
			g_main_loop_running = false;
		}
	}

	void SyncStatusAlpha() {
		if (!g_screen_provider) return;
		const int count = g_screen_provider->GetStatusAlphaCount();
		if (count <= 0) {
			g_status_alpha.clear();
			return;
		}
		g_status_alpha.resize(static_cast<size_t>(count));
		g_screen_provider->WriteStatusAlpha(g_status_alpha.data(), count);
	}

	casioemu::HardwareId HardwareIdFromCoreType(int core_type) {
		if (core_type < casioemu::HW_MIN || core_type > casioemu::HW_MAX) {
			printf("[CasioEmuCore][Error] Invalid hardware_id from core type: %d\n", core_type);
			std::abort();
		}
		return static_cast<casioemu::HardwareId>(core_type);
	}

	std::string SanitizeModelId(const char* model_id) {
		std::string sanitized;
		if (model_id) {
			for (const char* p = model_id; *p; ++p) {
				const unsigned char ch = static_cast<unsigned char>(*p);
				if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-') {
					sanitized.push_back(static_cast<char>(ch));
				}
			}
		}
		return sanitized.empty() ? "unknown" : sanitized;
	}

	void SetCoreModelId(const char* model_id) {
		g_model_id = SanitizeModelId(model_id);
		g_model_dir = std::string("/persist/") + g_model_id;
		std::filesystem::create_directories(g_model_dir);
		if (g_emulator) {
			g_emulator->model_path = g_model_dir;
		}
	}

	std::string CurrentWebModelDir() {
		return g_model_dir.empty() ? std::string("/persist/unknown") : g_model_dir;
	}

	casioemu::ModelInfo MakeWebModel(bool real_hardware, bool is_sample_rom, int pd_value, int model_type, bool legacy_ko, size_t rom_size) {
		const auto hardware_id = HardwareIdFromCoreType(model_type);
		casioemu::ModelInfo model{};
		model.csr_mask = hardware_id == casioemu::HW_SOLARII || hardware_id == casioemu::HW_TI_MULTI_VIEW ? 0x0 : 0xf;
		if (hardware_id == casioemu::HW_ES_PLUS) {
			model.csr_mask = rom_size > 0x20000 ? 0x3 : 0x1;
		}
		model.hardware_id = hardware_id;
		model.real_hardware = real_hardware;
		model.pd_value = static_cast<unsigned char>(pd_value & 0xff);
		model.interface_path = "";
		model.model_name = g_model_id;
		model.sprites["rsd_interface"]={};
		model.rom_path = kRomPath;
		if (hardware_id == casioemu::HW_FX_5800P) {
			model.flash_path = kFlashPath;
		}
		model.enable_new_screen = hardware_id == casioemu::HW_TI_MATH_PRINT;
		if (hardware_id == casioemu::HW_EPS6009) {
			model.screen_width = 96;
			model.screen_height = 31;
			model.screen_scale_y = 1.0f;
		}
		model.is_sample_rom = is_sample_rom;
		model.legacy_ko = legacy_ko;
		model.u16_mode = hardware_id == casioemu::HW_CLASSWIZ || hardware_id == casioemu::HW_CLASSWIZ_II || hardware_id == casioemu::HW_TI_MATH_PRINT;
		model.LARGE_model = hardware_id != casioemu::HW_SOLARII && hardware_id != casioemu::HW_TI_MULTI_VIEW && !casioemu::IsEpsFamily(hardware_id);
		model.ml620_mirroring = hardware_id != casioemu::HW_CLASSWIZ && hardware_id != casioemu::HW_TI_MULTI_VIEW && !casioemu::IsEpsFamily(hardware_id);
		model.ink_color = {0, 0, 0};
		if (casioemu::IsEpsFamily(hardware_id)) {
			const auto* descriptor = casioemu::FindHardwareDescriptor(hardware_id);
			// Dot-matrix status alphas share the first 192 entries of the pixel
			// buffer. Check against the model's status bits once hardware is known;
			// EPS6009 uses a separate segment layout and may have more indicators.
			if (descriptor->eps_status_size != 0) {
				if (g_web_status_indicators.size() > descriptor->eps_status_size * 8)
					throw std::runtime_error("Too many status indicators for the selected EPS model.");
				for (const auto& indicator : g_web_status_indicators) {
					if (indicator.byte_offset >= descriptor->eps_status_size)
						throw std::runtime_error("Status indicator byte is outside the selected EPS model's LCD status area.");
				}
			}
		}
		if (casioemu::IsEpsFamily(hardware_id) || hardware_id == casioemu::HW_TI_MULTI_VIEW)
			model.status_indicators = g_web_status_indicators;
		if (casioemu::IsEpsFamily(hardware_id)) {
			auto hexByte = [](int value) {
				char buffer[8]{};
				std::snprintf(buffer, sizeof(buffer), "0x%02X", static_cast<unsigned int>(value));
				return std::string(buffer);
			};
			model.extra[casioemu::model_extra::PortBInputMask] = hexByte(g_web_eps_config.port_b_mask);
			model.extra[casioemu::model_extra::PortBInputValue] = hexByte(g_web_eps_config.port_b_value);
			model.extra[casioemu::model_extra::PortCInputMask] = hexByte(g_web_eps_config.port_c_mask);
			model.extra[casioemu::model_extra::PortCInputValue] = hexByte(g_web_eps_config.port_c_value);
			if (g_web_eps_config.cycles_per_second > 0)
				model.extra[casioemu::model_extra::CyclesPerSecond] = std::to_string(g_web_eps_config.cycles_per_second);
			if (g_web_eps_config.timer1_source_hz > 0)
				model.extra[casioemu::model_extra::Timer1SourceHz] = std::to_string(g_web_eps_config.timer1_source_hz);
			if (g_web_eps_config.timer_cycle_divisor > 0)
				model.extra[casioemu::model_extra::TimerCycleDivisor] = std::to_string(g_web_eps_config.timer_cycle_divisor);
			if (g_web_eps_config.ice_timer_scheduling)
				model.extra[casioemu::model_extra::IceTimerScheduling] = "1";
		}
		if (hardware_id == casioemu::HW_TI_MULTI_VIEW)
			model.extra[casioemu::model_extra::TiDramBanks] = std::to_string(g_web_ti_dram_banks);
		if (!real_hardware) {
			model.extra[casioemu::model_extra::LimitSpeed] = "1";
		}
		const int ko_count = casioemu::IsEpsFamily(hardware_id) ? 16 : 8;
		const int ki_count = hardware_id == casioemu::HW_TI_MATH_PRINT || hardware_id == casioemu::HW_TI_MULTI_VIEW ? 16 : 8;
		for (int ko = 0; ko < ko_count; ++ko) {
			for (int ki = 0; ki < ki_count; ++ki) {
				casioemu::ButtonInfo button{};
				button.kiko = (ko << 4) | ki;
				button.keyname = "";
				model.buttons.push_back(button);
			}
		}
		casioemu::ButtonInfo on{};
		on.kiko = 0xFF;
		on.keyname = "";
		model.buttons.push_back(on);
		if (casioemu::IsEpsFamily(hardware_id) || hardware_id == casioemu::HW_TI_MATH_PRINT || hardware_id == casioemu::HW_TI_MULTI_VIEW) {
			casioemu::ButtonInfo reset{};
			reset.kiko = casioemu::BUTTON_KIKO_RESET;
			reset.keyname = "";
			model.buttons.push_back(reset);
		}
		return model;
	}

	bool WriteCoreFile(const char* path, const uint8_t* data, int len) {
		std::filesystem::create_directories(kCoreDir);
		std::ofstream out(path, std::ios::binary);
		if (!out) return false;
		out.write(reinterpret_cast<const char*>(data), len);
		return out.good();
	}

	bool WriteRomFile(const uint8_t* rom, int len) {
		return WriteCoreFile(kRomPath, rom, len);
	}

	bool WriteFlashFile(const uint8_t* flash, int len) {
		return WriteCoreFile(kFlashPath, flash, len);
	}

	std::vector<uint8_t> NormalizeSimulatorRomForWeb(const uint8_t* rom, int len, casioemu::HardwareId hardware_id) {
		std::vector<uint8_t> normalized(rom, rom + len);
		if (hardware_id == casioemu::HW_CLASSWIZ_II && normalized.size() >= 0x72000) {
			std::copy_n(normalized.begin() + 0x70000, 0x2000, normalized.begin() + 0x5E000);
		}
		return normalized;
	}

	casioemu::MMURegion* FindRegion(uint32_t addr) {
		for (auto* region : g_emulator->chipset.mmu.GetRegions()) {
			if (addr >= region->base && addr < region->base + region->size) return region;
		}
		return nullptr;
	}

	uint32_t NextRegionBase(uint32_t addr, uint32_t end) {
		uint32_t next = end;
		for (auto* region : g_emulator->chipset.mmu.GetRegions()) {
			if (region->base > addr && region->base < next) next = static_cast<uint32_t>(region->base);
		}
		return next;
	}

	bool IsRawMemoryRegion(const casioemu::MMURegion* region) {
		return region && (
			region->description == "BatteryBackedRAM" ||
			region->description == "BatteryBackedRAM/2" ||
			region->description == "Segment4");
	}

	constexpr uint32_t kFx5800pStateMagic = 0x53503835; // "58PS"
	constexpr uint32_t kFx5800pStateVersion = 1;
	constexpr int kFx5800pPramLen = 0x8000;
	constexpr int kFx5800pFlashLen = 0x80000;
	constexpr int kFx5800pStateHeaderLen = 20;

	void WriteLe32(uint8_t* out, uint32_t value) {
		out[0] = static_cast<uint8_t>(value & 0xff);
		out[1] = static_cast<uint8_t>((value >> 8) & 0xff);
		out[2] = static_cast<uint8_t>((value >> 16) & 0xff);
		out[3] = static_cast<uint8_t>((value >> 24) & 0xff);
	}

	uint32_t ReadLe32(const uint8_t* in) {
		return static_cast<uint32_t>(in[0]) |
			(static_cast<uint32_t>(in[1]) << 8) |
			(static_cast<uint32_t>(in[2]) << 16) |
			(static_cast<uint32_t>(in[3]) << 24);
	}

	IRam* GetRamPeripheral() {
		return g_emulator ? static_cast<IRam*>(g_emulator->chipset.QueryInterface(typeid(IRam).name())) : nullptr;
	}

	bool UserRamRange(uint32_t& addr, int& len) {
		if (!g_emulator) return false;
		if (casioemu::IsEpsFamily(g_emulator->hardware_id)) {
			if (!g_emulator->chipset.epscpu) return false;
			const uint32_t linear_size = g_emulator->chipset.epscpu->DebugLinearMemorySize();
			if (linear_size <= 0x80u) return false;
			addr = 0x80u;
			len = static_cast<int>(linear_size - addr);
			return true;
		}
		switch (g_emulator->hardware_id) {
		case casioemu::HW_CLASSWIZ_II:
			addr = 0x9000;
			len = 0x4000;
			return true;
		case casioemu::HW_ES_PLUS:
			addr = 0x8000;
			len = 0x2000;
			return true;
		case casioemu::HW_TI_MATH_PRINT:
		case casioemu::HW_FX_5800P:
			addr = static_cast<uint32_t>(casioemu::GetRamBaseAddr(g_emulator->hardware_id));
			len = static_cast<int>(casioemu::GetRamSize(g_emulator->hardware_id));
			return true;
		case casioemu::HW_SOLARII:
			addr = 0xE000;
			len = 0x1000;
			return true;
		default:
			addr = 0xD000;
			len = 0x2000;
			return true;
		}
	}

	int ReadDataBulk(uint32_t addr, int len, uint8_t* out) {
		if (g_emulator->chipset.cpu.reg_dsr) return -1;
		const uint32_t end = addr + static_cast<uint32_t>(len);
		uint32_t cur = addr;
		int out_pos = 0;
		while (cur < end) {
			auto* region = FindRegion(cur);
			if (!region || !region->read) {
				const uint32_t next = NextRegionBase(cur, end);
				const uint32_t chunk = std::max<uint32_t>(1, next - cur);
				std::memset(out + out_pos, 0, chunk);
				cur += chunk;
				out_pos += static_cast<int>(chunk);
				continue;
			}

			const uint32_t region_end = static_cast<uint32_t>(std::min<size_t>(region->base + region->size, end));
			const uint32_t chunk = region_end - cur;
			if (IsRawMemoryRegion(region)) {
				std::memcpy(out + out_pos, static_cast<uint8_t*>(region->userdata) + (cur - region->base), chunk);
			}
			else {
				for (uint32_t i = 0; i < chunk; ++i) {
					out[out_pos + i] = region->Peek(cur + i);
				}
			}
			cur += chunk;
			out_pos += static_cast<int>(chunk);
		}
		return 0;
	}

	int Fx5800pRamLen() {
		uint32_t addr = 0;
		int len = 0;
		return UserRamRange(addr, len) ? len : 0;
	}

	int Fx5800pPersistentStateSize() {
		const int ram_len = Fx5800pRamLen();
		if (ram_len <= 0) return 0;
		return kFx5800pStateHeaderLen + ram_len + kFx5800pPramLen + kFx5800pFlashLen;
	}

	int SaveFx5800pPersistentState(uint8_t* out, int max_len) {
		const int ram_len = Fx5800pRamLen();
		const int state_len = Fx5800pPersistentStateSize();
		if (state_len <= 0) return -2;
		if (max_len < state_len) return -state_len;

		IRam* ram = GetRamPeripheral();
		if (!ram || !ram->GetRam() || !ram->GetPRam()) return -3;
		if (static_cast<int>(g_emulator->chipset.flash_data.size()) < kFx5800pFlashLen) return -4;

		WriteLe32(out, kFx5800pStateMagic);
		WriteLe32(out + 4, kFx5800pStateVersion);
		WriteLe32(out + 8, static_cast<uint32_t>(ram_len));
		WriteLe32(out + 12, kFx5800pPramLen);
		WriteLe32(out + 16, kFx5800pFlashLen);

		int pos = kFx5800pStateHeaderLen;
		std::memcpy(out + pos, ram->GetRam(), ram_len);
		pos += ram_len;
		std::memcpy(out + pos, ram->GetPRam(), kFx5800pPramLen);
		pos += kFx5800pPramLen;
		std::memcpy(out + pos, g_emulator->chipset.flash_data.data(), kFx5800pFlashLen);
		return 0;
	}

	int LoadFx5800pPersistentState(const uint8_t* in, int len) {
		if (len < kFx5800pStateHeaderLen) return 2;
		if (ReadLe32(in) != kFx5800pStateMagic) return 3;
		if (ReadLe32(in + 4) != kFx5800pStateVersion) return 4;

		const int ram_len = static_cast<int>(ReadLe32(in + 8));
		const int pram_len = static_cast<int>(ReadLe32(in + 12));
		const int flash_len = static_cast<int>(ReadLe32(in + 16));
		const int expected_ram_len = Fx5800pRamLen();
		if (ram_len != expected_ram_len || pram_len != kFx5800pPramLen || flash_len != kFx5800pFlashLen) return 5;
		if (len < kFx5800pStateHeaderLen + ram_len + pram_len + flash_len) return 6;

		IRam* ram = GetRamPeripheral();
		if (!ram || !ram->GetRam() || !ram->GetPRam()) return 7;
		if (static_cast<int>(g_emulator->chipset.flash_data.size()) < flash_len) return 8;

		int pos = kFx5800pStateHeaderLen;
		std::memcpy(ram->GetRam(), in + pos, ram_len);
		pos += ram_len;
		std::memcpy(ram->GetPRam(), in + pos, pram_len);
		pos += pram_len;
		std::memcpy(g_emulator->chipset.flash_data.data(), in + pos, flash_len);
		return 0;
	}

	int InitRealRomCore(const uint8_t* rom, int len, const uint8_t* flash, int flash_len, int pd_value, int model_type, int legacy_ko) {
		if (!rom || len <= 0) return -1;
		const auto hardware_id = HardwareIdFromCoreType(model_type);
		const bool has_flash = flash && flash_len > 0;
		if (hardware_id == casioemu::HW_FX_5800P && (!has_flash || flash_len != 0x80000)) return -4;
		if (has_flash && casioemu::IsEpsFamily(hardware_id) && flash_len < 0x10000) return -4;
		try {

			StopMainLoop();

			g_sdl_keymap.clear();
			closeSession();
			if (!WriteRomFile(rom, len)) return -2;
			if (has_flash && !WriteFlashFile(flash, flash_len)) return -4;
			auto model = MakeWebModel(true, false, pd_value, model_type, legacy_ko != 0, len);
			// EPS W192 models may or may not have an external flash image. Only
			// attach the resource when the caller actually supplied one.
			if (has_flash && casioemu::IsEpsFamily(hardware_id))
				model.flash_path = kFlashPath;
			const auto model_dir = CurrentWebModelDir();
			std::filesystem::create_directories(model_dir);
			loadSession(model,model_dir,casioemu::Emulator::Storage::Host);

			RefreshScreenProvider();
			ResetClock();
			return 0;
		}
		catch (const std::exception& ex) {
			printf("[CasioEmuCore][Error] %s\n", ex.what());
			g_sdl_keymap.clear();
			closeSession();

			return -3;
		}
	}

}

extern "C" {

int casioemu_core_set_status_indicators(const uint32_t* packed, int count) {
	// MakeWebModel validates hardware-specific limits when the core is created.
	if (count < 0 || count > 4096 || (count > 0 && !packed)) return 1;
	std::vector<casioemu::StatusIndicatorInfo> indicators;
	indicators.reserve(static_cast<size_t>(count));
	std::set<std::pair<unsigned short, unsigned char>> used;
	for (int i = 0; i < count; ++i) {
		const auto byte_offset = static_cast<unsigned short>(packed[i] >> 8);
		const auto bit = static_cast<unsigned char>(packed[i] & 0xff);
		if (bit > 7 || !used.emplace(byte_offset, bit).second) return 2;
		indicators.push_back({"status" + std::to_string(i), byte_offset, bit});
	}
	g_web_status_indicators = std::move(indicators);
	return 0;
}

int casioemu_core_set_eps_config(
	int port_b_mask, int port_b_value, int port_c_mask, int port_c_value,
	int cycles_per_second, int timer1_source_hz, int timer_cycle_divisor,
	int ice_timer_scheduling) {
	if (port_b_mask < 0 || port_b_mask > 0xff || port_b_value < 0 || port_b_value > 0xff
		|| port_c_mask < 0 || port_c_mask > 0xff || port_c_value < 0 || port_c_value > 0xff
		|| cycles_per_second < 0 || timer1_source_hz < 0 || timer_cycle_divisor < 0
		|| (ice_timer_scheduling != 0 && ice_timer_scheduling != 1)) return 1;
	g_web_eps_config = {
		port_b_mask, port_b_value, port_c_mask, port_c_value,
		cycles_per_second, timer1_source_hz, timer_cycle_divisor,
		ice_timer_scheduling != 0,
	};
	return 0;
}

int casioemu_core_set_ti_dram_banks(int banks) {
	if (banks < 1 || banks > 14) return 1;
	g_web_ti_dram_banks = banks;
	return 0;
}

int casioemu_core_set_model_id(const char* model_id) {
	SetCoreModelId(model_id);
	return 0;
}

int casioemu_core_init_real_rom(const uint8_t* rom, int len, int pd_value, int model_type, int legacy_ko) {
	return InitRealRomCore(rom, len, nullptr, 0, pd_value, model_type, legacy_ko);
}

int casioemu_core_init_real_rom_with_flash(const uint8_t* rom, int rom_len, const uint8_t* flash, int flash_len, int pd_value, int model_type, int legacy_ko) {
	return InitRealRomCore(rom, rom_len, flash, flash_len, pd_value, model_type, legacy_ko);
}

int casioemu_core_init_sim_rom(const uint8_t* rom, int len, int is_sample_rom, int pd_value, int model_type, int legacy_ko) {
	if (!rom || len <= 0) return -1;
	try {

		StopMainLoop();

		g_sdl_keymap.clear();
		closeSession();
		const auto hardware_id = HardwareIdFromCoreType(model_type);
		auto normalized_rom = NormalizeSimulatorRomForWeb(rom, len, hardware_id);
		if (!WriteRomFile(normalized_rom.data(), static_cast<int>(normalized_rom.size()))) return -2;
		auto model = MakeWebModel(false, is_sample_rom != 0, pd_value, model_type, legacy_ko != 0, normalized_rom.size());
		const auto model_dir = CurrentWebModelDir();
		std::filesystem::create_directories(model_dir);
		loadSession(model,model_dir,casioemu::Emulator::Storage::Host);

		RefreshScreenProvider();
		ResetClock();
		return 0;
	}
	catch (const std::exception& ex) {
		printf("[CasioEmuCore][Error] %s\n", ex.what());
		g_sdl_keymap.clear();
		closeSession();

		return -3;
	}
}

void casioemu_core_shutdown() {
	StopMainLoop();

	g_sdl_keymap.clear();
	closeSession();

	g_screen_provider = nullptr;
	g_frame_rgba.clear();
	g_source_frame_rgba.clear();
	g_status_alpha.clear();
	g_snapshot_buffer.clear();
	g_qr_active = false;
	g_qr_version = 0;
	g_qr_revision = 0;
	g_qr_data.clear();
	g_frame_width = 0;
	g_frame_height = 0;
}

int casioemu_core_start() {
	if (!g_emulator) return 1;
	ResetClock();
	if (!g_main_loop_running) {
		emscripten_set_main_loop(CoreFrame, 0, 0);
		g_main_loop_running = true;
	}
	return 0;
}

void casioemu_core_stop() {
	StopMainLoop();
}

int casioemu_core_reset() {
	if (!g_emulator) return 1;
	session->reset();
	held.clear();
	++resetId;
	RefreshScreenProvider();
	ResetClock();
	return 0;
}

int casioemu_core_is_running() {
	return g_emulator && g_emulator->Running();
}

uint32_t casioemu_core_cpu_time() {
	return g_cpu_time;
}

int casioemu_core_qr_update() {
	if (!g_emulator) {
		g_qr_active = false;
		g_qr_version = 0;
		g_qr_revision = 0;
		g_qr_data.clear();
		return 0;
	}
	const auto state = casioemu::ReadDebugQr(*g_emulator);
	g_qr_active = state.Active;
	g_qr_version = state.Version;
	g_qr_revision = state.Revision;
	g_qr_data = state.Complete ? state.Data : std::string{};
	return state.Complete ? 1 : 0;
}

int casioemu_core_qr_active() {
	return g_qr_active ? 1 : 0;
}

int casioemu_core_qr_version() {
	return g_qr_version;
}

uint32_t casioemu_core_qr_revision() {
	return static_cast<uint32_t>(g_qr_revision);
}

const char* casioemu_core_qr_data() {
	return g_qr_data.c_str();
}

int casioemu_core_button_event(int kiko, int pressed) {
	if (!g_emulator) return 1;
	auto keyboard = g_emulator->chipset.QueryInterface<casioemu::IKeyboardAutomation>();
	if (!keyboard) return 2;
	if (kiko < 0 || kiko > 0xFF) return 3;
	keyboard->PressCode(static_cast<uint8_t>(kiko), pressed != 0);
	if (pressed) held.insert(kiko);
	else held.erase(kiko);
	return 0;
}

int casioemu_core_sdl_key_event(int keycode, int pressed) {
	if (!g_emulator) return 1;
	auto keyboard = g_emulator->chipset.QueryInterface<casioemu::IKeyboardAutomation>();
	if (!keyboard) return 2;
	if (const auto key = g_sdl_keymap.find(keycode); key != g_sdl_keymap.end()) {
		keyboard->ApplyKey(key->second, pressed != 0, false, keycode, false);
		if (pressed) held.insert(key->second);
		else held.erase(key->second);
	}
	return 0;
}

int casioemu_core_bind_sdl_key(int keycode, int kiko) {
	if (!g_emulator) return 1;
	auto keyboard = g_emulator->chipset.QueryInterface<casioemu::IKeyboardAutomation>();
	if (!keyboard) return 2;
	if (kiko < 0 || kiko > 0xFF) return 3;
	if (keyboard->StateOf(static_cast<uint8_t>(kiko)).valid)
		g_sdl_keymap[keycode] = static_cast<uint8_t>(kiko);
	return 0;
}

int casioemu_core_set_display_color(int r, int g, int b) {
	g_display_r = static_cast<uint8_t>(std::clamp(r, 0, 255));
	g_display_g = static_cast<uint8_t>(std::clamp(g, 0, 255));
	g_display_b = static_cast<uint8_t>(std::clamp(b, 0, 255));
	return 0;
}

int casioemu_core_set_lcd_ghosting(int enabled) {
	casioemu::lcd_platform::ghosting = enabled != 0;
	return 0;
}

int casioemu_core_set_screen_shadow(int enabled, double alpha_scale) {
	screen_residual_enabled = enabled != 0;
	if (std::isfinite(alpha_scale)) {
		screen_residual_alpha_scale = static_cast<float>(std::clamp(alpha_scale, 0.0, 1.0));
	}
	return 0;
}

int casioemu_core_update_frame() {
	if (!g_emulator || !g_screen_provider) return 1;
	g_screen_provider->UpdateFrameAlpha();
	g_frame_width = g_screen_provider->GetFrameWidth();
	g_frame_height = g_screen_provider->GetFrameHeight();
	g_frame_rgba.resize(static_cast<size_t>(g_frame_width) * static_cast<size_t>(g_frame_height) * 4);
	g_source_frame_rgba.resize(static_cast<size_t>(g_frame_width) * static_cast<size_t>(g_frame_height) * 4);
	const auto& color = g_emulator->ModelDefinition.ink_color;
	g_screen_provider->WriteFrameRgba(g_source_frame_rgba.data(), color.r, color.g, color.b);
	const bool has_embedded_status_row = g_emulator->hardware_id != casioemu::HW_EPS6009;
	const int source_start_row = has_embedded_status_row ? 1 : 0;
	const int display_height = std::max(0, g_frame_height - source_start_row);
	g_frame_rgba.resize(static_cast<size_t>(g_frame_width) * static_cast<size_t>(display_height) * 4);
	for (int y = 0; y < display_height; ++y) {
		const auto* src = g_source_frame_rgba.data() + (static_cast<size_t>(source_start_row + y) * g_frame_width * 4);
		auto* dst = g_frame_rgba.data() + (static_cast<size_t>(y) * g_frame_width * 4);
		for (int x = 0; x < g_frame_width; ++x) {
			dst[x * 4] = g_display_r;
			dst[x * 4 + 1] = g_display_g;
			dst[x * 4 + 2] = g_display_b;
			dst[x * 4 + 3] = src[x * 4 + 3];
		}
	}
	SyncStatusAlpha();
	g_frame_height = display_height;
	return 0;
}

uint32_t casioemu_core_frame_ptr() {
	return g_frame_rgba.empty() ? 0 : reinterpret_cast<uint32_t>(g_frame_rgba.data());
}

int casioemu_core_frame_width() {
	return g_frame_width;
}

int casioemu_core_frame_height() {
	return g_frame_height;
}

uint32_t casioemu_core_status_alpha_ptr() {
	return g_status_alpha.empty() ? 0 : reinterpret_cast<uint32_t>(g_status_alpha.data());
}

int casioemu_core_status_alpha_len() {
	return static_cast<int>(g_status_alpha.size());
}

int casioemu_core_set_solar_voltage(double voltage) {
	if (!g_emulator) return 1;
	if (!std::isfinite(voltage)) return 2;
	g_emulator->SolarPanelVoltage = static_cast<float>(voltage);
	return 0;
}

int casioemu_core_set_battery_voltage(double voltage) {
	if (!g_emulator) return 1;
	if (!std::isfinite(voltage)) return 2;
	g_emulator->BatteryVoltage = static_cast<float>(voltage);
	return 0;
}

int casioemu_core_user_ram_size() {
	uint32_t addr = 0;
	int len = 0;
	return UserRamRange(addr, len) ? len : 0;
}

int casioemu_core_save_user_ram(uint8_t* out, int max_len) {
	if (!g_emulator || !out || max_len < 0) return -1;
	uint32_t addr = 0;
	int len = 0;
	if (!UserRamRange(addr, len)) return -2;
	if (max_len < len) return -len;
	if (casioemu::IsEpsFamily(g_emulator->hardware_id)) {
		if (!g_emulator->chipset.epscpu) return -2;
		for (int i = 0; i < len; ++i)
			out[i] = g_emulator->chipset.epscpu->ReadDebugMemory(addr + static_cast<uint32_t>(i));
		return 0;
	}
	return ReadDataBulk(addr, len, out);
}

int casioemu_core_load_user_ram(const uint8_t* in, int len) {
	if (!g_emulator || !in || len < 0) return 1;
	uint32_t addr = 0;
	int ram_len = 0;
	if (!UserRamRange(addr, ram_len)) return 2;
	const int copy_len = std::min(len, ram_len);
	if (casioemu::IsEpsFamily(g_emulator->hardware_id)) {
		if (!g_emulator->chipset.epscpu) return 2;
		for (int i = 0; i < copy_len; ++i)
			g_emulator->chipset.epscpu->WriteDebugMemory(addr + static_cast<uint32_t>(i), in[i]);
		return 0;
	}
	for (int i = 0; i < copy_len; ++i) {
		g_emulator->chipset.mmu.WriteData(addr + i, in[i], false);
	}
	return 0;
}

int casioemu_core_persistent_ram_size() {
	if (!g_emulator) return 0;
	if (g_emulator->hardware_id == casioemu::HW_FX_5800P) {
		return Fx5800pPersistentStateSize();
	}
	return casioemu_core_user_ram_size();
}

int casioemu_core_save_persistent_ram(uint8_t* out, int max_len) {
	if (!g_emulator || !out || max_len < 0) return -1;
	if (g_emulator->hardware_id == casioemu::HW_FX_5800P) {
		return SaveFx5800pPersistentState(out, max_len);
	}
	return casioemu_core_save_user_ram(out, max_len);
}

int casioemu_core_load_persistent_ram(const uint8_t* in, int len) {
	if (!g_emulator || !in || len < 0) return 1;
	if (g_emulator->hardware_id == casioemu::HW_FX_5800P) {
		return LoadFx5800pPersistentState(in, len);
	}
	return casioemu_core_load_user_ram(in, len);
}

uint32_t casioemu_core_snapshot_ptr() {
	return g_snapshot_buffer.empty() ? 0 : reinterpret_cast<uint32_t>(g_snapshot_buffer.data());
}

int casioemu_core_snapshot_len() {
	return static_cast<int>(g_snapshot_buffer.size());
}

int casioemu_core_save_snapshot() {
	if (!g_emulator) return 1;
	try {
		const std::filesystem::path snapshot_path = std::filesystem::path(kCoreDir) / "state.snapshot";
		std::filesystem::create_directories(kCoreDir);
		SnapshotManager manager;
		const uint32_t id = casioemu::SaveDebugSnapshot(*g_emulator,manager,0,"webemu",true);
		manager.ExportNode(snapshot_path, id);
		std::ifstream in(snapshot_path, std::ios::binary);
		if (!in) return 2;
		g_snapshot_buffer.assign(
			std::istreambuf_iterator<char>(in),
			std::istreambuf_iterator<char>());
		return g_snapshot_buffer.empty() ? 3 : 0;
	}
	catch (const std::exception& ex) {
		printf("[CasioEmuCore][Snapshot][Error] %s\n", ex.what());
		g_snapshot_buffer.clear();
		return 4;
	}
}

int casioemu_core_load_snapshot(const uint8_t* in, int len) {
	if (!g_emulator || !in || len <= 0) return 1;
	try {
		const std::filesystem::path snapshot_path = std::filesystem::path(kCoreDir) / "state.snapshot";
		std::filesystem::create_directories(kCoreDir);
		{
			std::ofstream out(snapshot_path, std::ios::binary);
			if (!out) return 2;
			out.write(reinterpret_cast<const char*>(in), len);
			if (!out.good()) return 3;
		}
		SnapshotManager manager;
		manager.ImportFromFile(snapshot_path);
		if (manager.Nodes.empty()) return 4;
		casioemu::RestoreDebugSnapshot(*g_emulator,manager,manager.Nodes.front().Id);
		RefreshScreenProvider();
		ResetClock();
		return 0;
	}
	catch (const std::exception& ex) {
		printf("[CasioEmuCore][Snapshot][Error] %s\n", ex.what());
		return 5;
	}
}

}

static uint32_t rom_info_addr(int hw) {
	switch (hw) {
		case 3: return 0x1fff4; // HW_ES_PLUS
		case 4: return 0x3ffee; // HW_CLASSWIZ
		case 5: return 0x5ffee; // HW_CLASSWIZ_II
		default: return 0;
	}
}

extern "C" const char* casioemu_core_rom_version() {
	static char buffer[32] = {};
	if (!g_emulator) return "";
	const auto hw = g_emulator->ModelDefinition.hardware_id;

	if (hw == casioemu::HW_FX_5800P) {
		std::ifstream rom(kRomPath, std::ios::binary);
		std::ifstream flash(kFlashPath, std::ios::binary);
		if (!rom || !flash) return "";

		std::vector<byte> rom_data{std::istreambuf_iterator<char>{rom.rdbuf()}, std::istreambuf_iterator<char>{}};
		std::vector<byte> flash_data{std::istreambuf_iterator<char>{flash.rdbuf()}, std::istreambuf_iterator<char>{}};
		auto ri = rom_info(rom_data, flash_data, false);
		if (!ri.ok) return "";
		snprintf(buffer, sizeof(buffer), "%.8s (%04X)", ri.ver, ri.desired_sum);
		return buffer;
	}

	const uint32_t addr = rom_info_addr(hw);
	if (!addr) return "";

	std::ifstream rom(kRomPath, std::ios::binary);
	if (!rom) return "";

	char name[7] = {};
	char ver[3] = {};
	unsigned char sum[2] = {};
	rom.seekg(addr); rom.read(name, 6);
	rom.seekg(addr + 6); rom.read(ver, 2);
	rom.seekg(addr + 8); rom.read(reinterpret_cast<char*>(sum), 2);
	snprintf(buffer, sizeof(buffer), "%.6s %.2s (%04X)", name, ver, sum[1] * 0x100 + sum[0]);
	return buffer;
}

namespace {
	using namespace casioemu;
	using namespace casioemu::server;
	Bytes output;
	Json exchangePackets(const Json &cmd, unsigned channel) {
		const auto &op = cmd.at(0);
		if (!channel && op == "library") {
			// The worker stages large input files in MEMFS, outside the command stack.
			const auto action = cmd.at(1).get<std::string>();
			if (action == "lcdPolicy")
				return {{"settings",lcd_platform::DefaultSettings()},{"rates",lcd_platform::kFrameRates},
					{"maxBytes",lcd_platform::kSettingsBytes}};
			if (action == "lcdSettings") {
				const auto body=cmd.at(2).get<std::string>();
				if (body.size()>lcd_platform::kSettingsBytes) return {{"error","invalid"},{"status",413}};
				auto value=Json::parse(body,nullptr,false);
				if (!lcd_platform::ValidSettings(value)) throw library::ServiceError(library::Failure::invalid,"invalid");
				return value;
			}
			const auto path = cmd.at(2).get<std::string>();
			if (action == "fileManifest" || action == "validateFiles") {
				std::ifstream input("/tmp/import-files.json",std::ios::binary);
				if (!input) throw library::ServiceError(library::Failure::invalid,"invalid-model");
				std::string text(library::maxImportManifestBytes+1,'\0');
				input.read(text.data(),text.size());
				text.resize(static_cast<std::size_t>(input.gcount()));
				const auto manifest=library::parseImportManifest(text);
				if (action == "validateFiles") {
					library::validateStagedImport(path,manifest);
					return true;
				}
				return {{"folder",manifest.folder},{"files",manifest.files}};
			}
			if (action == "startup") return Json{{"notice",startup_copyright_warn},{"licenses",licenses_str},{"tag",""},{"commit",""}};
			if (action == "clone") {
				library::copyModel(path,cmd.at(3).get<std::string>(),cmd.at(4));
				return true;
			}
			if (action == "editor") return library::readEditor(path);
			if (action == "save") {
				std::ifstream input("/tmp/editor.json");
				auto updated = library::saveEditor(path, Json::parse(input));
				return library::editorSnapshot(path, updated);
			}
			if (action == "export") {
				const auto bytes = library::exportPackage(path, cmd.at(3).get<std::string>());
				return Json::binary(Bytes(bytes.begin(), bytes.end()));
			}
			if (action == "import") {
				std::ifstream input("/tmp/import.package", std::ios::binary);
				std::string bytes{std::istreambuf_iterator<char>(input), {}};
				std::string folder;
				library::importPackage("/tmp", bytes, path, cmd.at(3).get<std::string>(),
					[&](const auto &dest) { folder = dest.filename().string(); });
				return folder;
			}
			throw std::invalid_argument("Unknown library operation");
		}
		if (op == "inspect" || op == "load") {
			std::string path = cmd.at(1);
			ModelInfo m{};
			std::string error;
			if (!LoadModelInfoFromFolder(path, m, nullptr, &error, true))
				throw std::runtime_error(error);
			if (!m.sprites.count("rsd_pixel") && m.hardware_id != HW_SOLARII)
				throw std::runtime_error("Missing pixel sprite");
			const auto &face = m.sprites.at("rsd_interface");
			if (op == "inspect") {
				if (!std::filesystem::is_regular_file(std::filesystem::path(path) / m.rom_path) ||
					!std::filesystem::is_regular_file(std::filesystem::path(path) / m.interface_path) ||
					(!m.flash_path.empty() &&
					 !std::filesystem::is_regular_file(std::filesystem::path(path) / m.flash_path)))
					throw std::runtime_error("Missing model file");
				auto info = library::inspectFirmware(path, m);
				info.update(Json{{"name", m.model_name},
								 {"hardware", m.hardware_id},
								 {"real", m.real_hardware},
								 {"panel", m.interface_path},
								 {"width", face.dest.w},
								 {"height", face.dest.h},
								 {"source", wire::rect(face.src)},
								 {"face", wire::rect(face.dest)},
								 {"board", !m.board_path.empty()},
								 {"panelSvg", IsSvgInterface(m.interface_path)}});
				return info;
			}
			casioemu_core_shutdown();
			loadSession(m, path, Emulator::Storage::ModelFiles);
			RefreshScreenProvider();
			return true;
		}
		if (!session)
			throw std::runtime_error("No active emulator");
		auto &core = *session;
		Json out = Json::array();
		if (op == "attach") {
			out.push_back(wire::describe(
				g_emulator->ModelDefinition, core.width, core.height, core.screen->GetStatusAlphaCount(),
				[&](int i) { return core.screen->StatusSpriteName(i); }, core.buzzer != nullptr));
		} else if (op == wire::detach) {
			core.detach(channel);
			channels.erase(channel);
			return out;
		} else if (wire::isSubscription(cmd) || wire::isDebugRequest(cmd)) {
			auto request = cmd;
			request.push_back(channel);
			if (op == wire::debug) {
				out.push_back(debugCommand(core, noPlugins, request));
				if (core.restored) {
					core.restored = false;
					held.clear();
					++resetId;
				}
				core.tools.finishBatch();
			} else
				channels[channel].streams.configure(request);
		} else if (op == wire::key) {
			if (core.cpuDue(platform::Milliseconds()))
				PumpEmulationClock();
			const auto code = cmd.at(1).get<uint8_t>();
			core.key(code, cmd.at(2));
			if (core.keyPressed(code))
				held.insert(code);
			else
				held.erase(code);
		} else if (op == wire::release) {
			core.releaseAll();
			held.clear();
		} else if (op == wire::pause)
			core.pause(cmd.at(1));
		else if (op == wire::reset) {
			core.reset();
			held.clear();
			++resetId;
		} else if (op == "save") {
			g_emulator->chipset.PersistStorage();
			return out;
		} else if (op != "poll")
			throw std::invalid_argument("Unknown command");
		if (op == "poll" || op == "attach" || op == wire::pause || op == wire::reset) {
			core.screen->UpdateFrameAlpha();
			core.capture();
			std::erase_if(held, [&](int key) { return !core.keyPressed(uint8_t(key)); });
			auto &last = channels[channel];
			if (op == "attach" || last.pixels != core.pixels || last.status != core.status || last.keys != held ||
				last.paused != core.paused() || last.reset != resetId || last.revision != core.tools.version()) {
				last.pixels = core.pixels;
				last.status = core.status;
				last.keys = held;
				last.paused = core.paused();
				last.reset = resetId;
				last.revision = core.tools.version();
				out.push_back(
					wire::displayFrame(++seq, last.paused, last.pixels, last.status, held, resetId, last.revision));
			}
			last.streams.publish(core, noPlugins, platform::Milliseconds(),
								 [&](uint64_t owner, uint8_t, const Json &data) {
									 if (owner == channel)
										 out.push_back(data);
									 return true;
								 });
		}
		return out;
	}
} // namespace
extern "C" EMSCRIPTEN_KEEPALIVE const uint8_t *casioemu_core_exchange(unsigned channel, const uint8_t *data,
																	  int length) {
	try {
		auto cmd = Json::from_msgpack(data, data + length);
		if (!(channel == 0 && length <= 8192 && cmd.is_array() && !cmd.empty() && cmd[0] == "library") &&
			!wire::validSize(cmd, length))
			throw std::invalid_argument("Invalid command");
		output = Json::to_msgpack(exchangePackets(cmd, channel));
	} catch (const library::ServiceError &e) {
		output = Json::to_msgpack(Json{{"error",e.what()},{"field",e.field},{"detail",e.detail},
			{"status",e.kind==library::Failure::conflict?409:e.kind==library::Failure::rejected?422:400}});
	} catch (const std::exception &e) {
		output = Json::to_msgpack(Json{{"error", e.what()}});
	}
	return output.data();
}
extern "C" EMSCRIPTEN_KEEPALIVE unsigned casioemu_core_exchange_size() { return output.size(); }

int main() { return 0; }
