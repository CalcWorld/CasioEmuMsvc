#include "Models/ModelExtraKeys.hpp"
#include "Emulator.hpp"
#include "Peripheral/Screen.hpp"
#include "Chipset/T4xCore.hpp"
#include "Chipset/Chipset.hpp"
#include "Logger.hpp"
#include "ModelConfig.h"
#include "ModelInfo.h"
#include "Platform/Clock.hpp"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <utility>

namespace casioemu {
	namespace {
		unsigned int GetLimitedCyclesPerSecond(int hardware_id) {
			switch (hardware_id) {
			// case HW_FX_5800P:
			case HW_ES_PLUS:
				return 128 * 1024 * 2;
			case HW_SOLARII:
				return 64 * 1024 * 2;
			case HW_CLASSWIZ:
				return 1024 * 1024 * 2;
			default:
				return 2048 * 1024 * 2;
			}
		}

		unsigned int GetEpsCyclesPerSecond(const ModelInfo& model) {
			constexpr unsigned int default_cycles_per_second = 100000;
			const auto iter = model.extra.find(model_extra::CyclesPerSecond);
			if (iter == model.extra.end())
				return default_cycles_per_second;

			try {
				std::size_t pos = 0;
				const auto value = std::stoull(iter->second, &pos, 0);
				if (pos != iter->second.size() || value == 0 ||
					value > std::numeric_limits<unsigned int>::max())
					PANIC("Invalid EPS6800 cycles_per_second value: %s",iter->second.c_str());
				return static_cast<unsigned int>(value);
			}
			catch (const std::exception&) {
				PANIC("Invalid EPS6800 cycles_per_second value: %s",iter->second.c_str());
			}
			return default_cycles_per_second;
		}

		unsigned int GetEpsTimer1SourceHz(const ModelInfo& model) {
			const auto iter = model.extra.find(model_extra::Timer1SourceHz);
			if (iter == model.extra.end())
				return 0;

			try {
				std::size_t pos = 0;
				const auto value = std::stoull(iter->second, &pos, 0);
				if (pos != iter->second.size() || value == 0 ||
					value > std::numeric_limits<unsigned int>::max())
					PANIC("Invalid EPS6800 timer1_source_hz value: %s",iter->second.c_str());
				return static_cast<unsigned int>(value);
			}
			catch (const std::exception&) {
				PANIC("Invalid EPS6800 timer1_source_hz value: %s",iter->second.c_str());
			}
			return 0;
		}

		bool ShouldLimitSpeed(const ModelInfo& model) {
			return model.hardware_id == HW_TI_MULTI_VIEW || IsEpsFamily(model.hardware_id) || model.real_hardware ||
				model.extra.find(model_extra::LimitSpeed) != model.extra.end();
		}

		unsigned int GetTimerInterval(int hardware_id) {
			const auto* descriptor = FindHardwareDescriptor(static_cast<unsigned short>(hardware_id));
			return descriptor ? descriptor->timer_interval_ms : 20;
		}

	}

	Emulator::Emulator(std::map<std::string, std::string>& args, bool paused,
		std::shared_ptr<ModelResourceStore> resources, std::filesystem::path resourceRoot)
		: Paused(paused), m_step_requested(false), model_resources(std::move(resources)),
		  resource_root(std::move(resourceRoot)), argv_map(args),
		  chipset_owner(std::make_unique<Chipset>(*this)), chipset(*chipset_owner) {
		model_path = argv_map["model"];
		pause_on_mem_error = argv_map.contains("pause_on_mem_error");
		LoadModelDefinition();
		Initialise();
		if (argv_map.contains("paused")) SetPaused(true);
	}

	Emulator::Emulator(ModelInfo def, bool paused, bool noPresentation, std::string modelPath, std::shared_ptr<ModelResourceStore> resources, Storage persistence)
		: Paused(paused), headless(noPresentation), m_step_requested(false),
		  model_path(std::move(modelPath)), pause_on_mem_error(false), model_resources(std::move(resources)),
		  storage(persistence), ModelDefinition(std::move(def)), chipset_owner(std::make_unique<Chipset>(*this)),
		  chipset(*chipset_owner) {
		Initialise();
	}

	void Emulator::Initialise() {
		const auto id = ModelDefinition.hardware_id;
		if (id < HW_MIN || id > HW_MAX)
			PANIC("Unknown hardware id %d\n", id);
		hardware_id = static_cast<HardwareId>(id);
		if (IsEpsSegmentLcd(hardware_id) && ModelDefinition.status_indicators.size() > ScreenAlphaFrame::Capacity)
			throw std::runtime_error("Invalid LCD status count");
		cycles_per_second = ShouldLimitSpeed(ModelDefinition)
			? GetLimitedCyclesPerSecond(id) : 1024 * 1024 * 8;
		if (IsEpsFamily(hardware_id)) {
			cycles_per_second = GetEpsCyclesPerSecond(ModelDefinition);
			eps_timer1_source_hz = GetEpsTimer1SourceHz(ModelDefinition);
		}
		if (hardware_id == HW_TI_MULTI_VIEW) cycles_per_second = 1000000;
		timer_interval = GetTimerInterval(id);
		cycles.Setup(cycles_per_second, timer_interval);
		BatteryVoltage = 1.5;
		SolarPanelVoltage = 1.5;
		chipset.Setup();
		chipset.SetupInternals();
		cycles.Reset();
		// Reset CPU/SFR state after restoring model resources, before any host
		// can schedule a CPU batch. This does not discard saved RAM.
		chipset.Reset();
	}

	Emulator::~Emulator() {
		StopScheduler();
		debugExecution.reset();
		// Chipset destruction flushes persistent storage and joins its workers.
		// Do that while all members referenced by peripherals are still alive.
		chipset_owner.reset();
	}

	void Emulator::StartDesktopScheduler() {
#ifndef __EMSCRIPTEN__
		if (tick_thread.joinable()) return;
		const bool limited = ShouldLimitSpeed(ModelDefinition);
		const bool schedulePeripheral = !limited || !ModelDefinition.real_hardware;
		tick_thread = std::thread([this, limited, schedulePeripheral] {
			using Clock = std::chrono::steady_clock;
			auto nextCpu = Clock::now();
			auto nextPeripheral = nextCpu + std::chrono::milliseconds(25);
			auto nextHost = nextCpu;
			while (Running()) {
				const auto now = Clock::now();
				if (now >= nextHost) {
					HostTick(platform::Milliseconds());
					nextHost = now + std::chrono::milliseconds(1);
				}
				if (schedulePeripheral && now >= nextPeripheral) {
					chipset.EmulatorTick();
					nextPeripheral = now + std::chrono::milliseconds(25);
				}
				if (limited) {
					if (now >= nextCpu) {
						TimerCallback();
						nextCpu = std::max(nextCpu + std::chrono::milliseconds(timer_interval), Clock::now());
					}
					auto wake = std::min(nextCpu, nextHost);
					if (schedulePeripheral) wake = std::min(wake, nextPeripheral);
					std::this_thread::sleep_until(wake);
				} else if (!GetPaused()) {
					const std::lock_guard execution_lock(access_mx);
					Tick();
				} else {
					std::this_thread::sleep_until(nextHost);
				}
			}
		});
#endif
	}

	void Emulator::StopScheduler() {
		Shutdown();
		if (tick_thread.joinable())
			tick_thread.join();
	}

	void Emulator::HostTick(std::uint64_t now) { chipset.HostTick(now); }

	void Emulator::HandleMemoryError() {
		if (pause_on_mem_error) {
			logger::Warn("Core","Execution paused due to memory error");
			SetPaused(true);
		}
	}

	void Emulator::LoadModelDefinition() {
		std::string error, diagnostic;
		const bool loaded = model_resources
			? LoadModelInfoFromResourceStore(*model_resources,ModelDefinition,&error,&diagnostic)
			: LoadModelInfoFromFolder(std::filesystem::path(model_path),ModelDefinition,nullptr,&error,true,&diagnostic);
		if (!loaded)
			PANIC("Failed to load model configuration: %s",diagnostic.c_str());
	}

	std::string Emulator::GetModelFilePath(std::string relative_path) const {
		if (model_resources) return {};
		return (resource_root / std::filesystem::path(model_path) / relative_path).string();
	}

	bool Emulator::HasModelResource(const std::string& name) const {
		if (model_resources) return model_resources->Exists(name);
		std::error_code ec;
		return std::filesystem::is_regular_file(GetModelFilePath(name), ec);
	}

	std::vector<std::uint8_t> Emulator::ReadModelResource(const std::string& name) const {
		if (model_resources) return model_resources->Read(name);
		std::ifstream stream(GetModelFilePath(name), std::ios::binary);
		if (!stream) throw ModelDiagnosticError("Cannot open model resource: "+name,"Cannot open model resource: "+ModelResourceNameForLog(name));
		return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
	}

	void Emulator::WriteModelSessionResource(const std::string& name, const std::vector<std::uint8_t>& data) {
		if (model_resources) {
			model_resources->WriteSession(name, data);
			return;
		}
		std::ofstream stream(GetModelFilePath(name), std::ios::binary);
		if (!stream || !stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size())))
			throw ModelDiagnosticError("Cannot write model resource: "+name,"Cannot write model resource: "+ModelResourceNameForLog(name));
	}

	void Emulator::TimerCallback(std::uint64_t deadline) {
        // The legacy scheduler does not keep a partial batch across callbacks.
        const std::lock_guard execution_lock(access_mx);
        RunCpuSlice(false,(hardware_id==HW_TI_MULTI_VIEW || IsEpsFamily(hardware_id))?0:deadline,true);
        cycles.pending=0;
    }

    void Emulator::DiscardCpuWork() {
        const std::lock_guard execution_lock(access_mx);
        cycles.pending=0;
    }

    bool Emulator::RunCpuSlice(bool continuing, std::uint64_t deadline, bool synchronousHooks, unsigned elapsedMs) {
        const std::lock_guard execution_lock(access_mx);
        const bool ti=hardware_id==HW_TI_MULTI_VIEW;
        const bool eps=IsEpsFamily(hardware_id);
        // T4x/EPS advance in whole hardware frames, not individual Nx ticks.
        // Keep sub-frame fractional cycles separately from unfinished work.
        const uint64_t quantum=ti?1000:eps?4000:1;
        if (!continuing) {
            cycles.pending=cycles.GetDelta(elapsedMs?elapsedMs:cycles.timer_interval);
            if (ti || eps) {
                const auto total=frame_cycle_remainder.load(std::memory_order_relaxed)+cycles.pending;
                frame_cycle_remainder.store(total%quantum,std::memory_order_relaxed);
                cycles.pending=total-total%quantum;
            }
        }
        auto clearPaused=[&] {
            cycles.pending=0;
            if (ti || eps) frame_cycle_remainder.store(0,std::memory_order_relaxed);
            if (eps) eps_timer1_cycle_remainder.store(0,std::memory_order_relaxed);
        };
        if (Paused) { clearPaused(); return true; }

        unsigned untilCheck=0;
        while (cycles.pending>=quantum) {
            // A wall-clock deadline protects the command/LCD loop even at
            // an unattainably high configured CPS. Normal Nx ticks are very
            // small; sample the clock in batches to avoid per-tick overhead.
            if (deadline && (!untilCheck || synchronousHooks || ti || eps)) {
                if (platform::Milliseconds()>=deadline) return false;
                untilCheck=128;
            }
            if (ti) chipset.RunTiMultiViewFrame();
            else if (eps) {
                uint32_t timer1_cycles=0;
                if (eps_timer1_source_hz) {
                    const auto numerator=eps_timer1_cycle_remainder.load(std::memory_order_relaxed)+
                        quantum*eps_timer1_source_hz;
                    timer1_cycles=static_cast<uint32_t>(numerator/cycles.cycles_per_second);
                    eps_timer1_cycle_remainder.store(numerator%cycles.cycles_per_second,std::memory_order_relaxed);
                }
                if (chipset.RunEpsFrame(timer1_cycles)) SetPaused(true);
            } else {
                Tick();
                if (chipset.WaitingForTiKey()) { cycles.pending=0; return true; }
                if (untilCheck) --untilCheck;
            }
            if (Paused) { clearPaused(); return true; }
            // The debit is after one whole hardware execution unit.
            // Clock setup from a synchronous hook can itself clear the debt.
            if (cycles.pending<quantum) return true;
            cycles.pending-=quantum;
        }
        return true;
    }

	void Emulator::Tick() {
		chipset.Tick();
	}

	bool Emulator::Running() {
		return running;
	}

	bool Emulator::GetPaused() {
		return Paused.load(std::memory_order_relaxed);
	}

	void Emulator::Shutdown() {
		// std::lock_guard<decltype(access_mx)> access_lock(access_mx);

		running = false;
	}

	void Emulator::SetPaused(bool _paused) {
		const std::lock_guard execution_lock(access_mx);
		if (!_paused && chipset.t4x && chipset.t4x->LastDebugStop().stopped())
			chipset.t4x->RequestContinue();
		Paused.store(_paused, std::memory_order_relaxed);
	}

	void Emulator::Cycles::Setup(std::uint64_t _cycles_per_second, unsigned int _timer_interval) {
		ticks_now = 0;
		cycles_emulated = 0;
        pending = 0;
		cycles_per_second = _cycles_per_second;
		timer_interval = _timer_interval;
	}

	void Emulator::Cycles::Reset() {
		ticks_now = 0;
		cycles_emulated = 0;
        pending = 0;
	}

	std::uint64_t Emulator::Cycles::GetDelta() {
        return GetDelta(timer_interval);
    }

    std::uint64_t Emulator::Cycles::GetDelta(unsigned elapsedMs) {
		ticks_now += elapsedMs;
		std::uint64_t cycles_to_have_been_emulated_by_now = ticks_now * cycles_per_second / 1000;
		std::uint64_t diff = cycles_to_have_been_emulated_by_now - cycles_emulated;
		cycles_emulated = cycles_to_have_been_emulated_by_now;
		return diff;
	}

	unsigned int Emulator::GetCyclesPerSecond() {
		return cycles.cycles_per_second;
	}

	void Emulator::SetClockSpeed(float speed) {
		const std::lock_guard execution_lock(access_mx);
		cycles.Setup((unsigned int)(cycles_per_second * speed), timer_interval);
		frame_cycle_remainder.store(0, std::memory_order_relaxed);
		eps_timer1_cycle_remainder.store(0, std::memory_order_relaxed);
	}

	FairRecursiveMutex::FairRecursiveMutex() : holding{}, recursive_count{} {
	}

	FairRecursiveMutex::~FairRecursiveMutex() {
		assert(0 == recursive_count);
	}

	void FairRecursiveMutex::lock() {
		std::unique_lock<std::mutex> lock(m);
		assert((holding == std::thread::id{}) == (recursive_count == 0));
		if (holding == std::this_thread::get_id()) {
			++recursive_count;
			return;
		}
		if (holding != std::thread::id{} or not waiting.empty()) {
			waiting.emplace();
			auto& c = waiting.back();
			c.wait(lock, [&] {
				assert(not waiting.empty());
				assert((holding == std::thread::id{}) == (recursive_count == 0));
				return recursive_count == 0 && &waiting.front() == &c;
				});
			waiting.pop();
		}
		assert(holding == std::thread::id{});
		assert(recursive_count == 0);
		holding = std::this_thread::get_id();
		recursive_count = 1;
	}

	void FairRecursiveMutex::unlock() {
		std::lock_guard<std::mutex> lock(m);
		assert(holding == std::this_thread::get_id());
		assert(recursive_count > 0);
		--recursive_count;
		if (recursive_count == 0) {
			holding = {};
			if (not waiting.empty())
				waiting.front().notify_one(); // the notify_one must be called while m is locked, otherwise the condition variable might be destroyed (as noted on https://en.cppreference.com/w/cpp/thread/condition_variable/notify_one)
		}
	}
} // namespace casioemu
