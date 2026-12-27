#pragma once
#include "Core/DebugEventBus.hpp"
#include "Snapshot.h"
#include "Config.hpp"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>

#include "ModelInfo.h"
#include "ModelResourceStore.h"
#include "QrCode.h"

namespace casioemu {
	class Chipset;
	class CPU;
	class MMU;

	/**
	 * A mutex that ensures that a thread cannot get the mutex right after it's released if there are another waiting thread.
	 */
	class FairRecursiveMutex {
		std::mutex m;
		std::thread::id holding;
		int recursive_count;
		std::queue<std::condition_variable> waiting;

	public:
		FairRecursiveMutex();
		~FairRecursiveMutex();
		void lock();
		void unlock();
	};

	class DebugExecution;

	class Emulator {
	public:
		unsigned int cycles_per_second;
		unsigned int eps_timer1_source_hz = 0;
		unsigned int timer_interval;
		/* Written by SetClockSpeed (UI thread) and by TimerCallback (timer
		 * thread); keep it atomic to avoid a data race. */
		std::atomic<std::uint64_t> frame_cycle_remainder{0};
		std::atomic<std::uint64_t> eps_timer1_cycle_remainder{0};
		std::atomic<bool> running{true};
		std::atomic<bool> Paused;
		bool headless = false;
		std::atomic<bool> m_step_requested;
		unsigned int last_frame_tick_count;
		std::string model_path;
		std::shared_ptr<ModelResourceStore> model_resources;
		bool pause_on_mem_error;

	private:
		std::thread tick_thread;
		std::filesystem::path resource_root;
		void Initialise();

	public:
		// Hosts consume optional physical effects; simulations never need a UI.
		std::function<void(unsigned)> vibration;
		void LoadModelDefinition();
		void TimerCallback(std::uint64_t deadline=0);
        // Native Worker slices a nominal clock batch without losing its unfinished
        // cycles. Ordinary desktop/WASM TimerCallback callers remain unbounded.
        bool RunCpuSlice(bool continuing, std::uint64_t deadline, bool synchronousHooks, unsigned elapsedMs=0);
        void DiscardCpuWork();
		void HostTick(std::uint64_t now);
		void StartDesktopScheduler();
		void StopScheduler();

	public:
		// A host supplying raw ROM bytes owns persistence through the RAM API.
		enum class Storage { ModelFiles, Host };
		const Storage storage = Storage::ModelFiles;
		ModelInfo ModelDefinition{};
		Emulator(std::map<std::string, std::string>& argv_map, bool Paused = false,
			std::shared_ptr<ModelResourceStore> resources = {}, std::filesystem::path resourceRoot = {});
		Emulator(ModelInfo def, bool paused = false, bool headless = true, std::string modelPath = "", std::shared_ptr<ModelResourceStore> resources = {}, Storage storage = Storage::ModelFiles);
		~Emulator();

		// Serializes execution with snapshot save/restore, including rollback.
		FairRecursiveMutex access_mx;
		DebugEventBus debugEvents;
		std::shared_ptr<DebugExecution> debugExecution;
		SnapshotManager snapshots;
		bool snapshotsLoaded = false;
		HardwareId hardware_id{HW_ES_PLUS};
		std::map<std::string, std::string> argv_map;

		// private:
	public:
		/**
		 * The cycle manager structure. This structure is reset every time the
		 * emulator starts emulating CPU cycles and in every timer callback
		 * it's queried for the number of cycles that need to be emulated in the
		 * callback. This ensures that only as many cycles are emulated in a period
		 * of time as many would be in real life.
		 *
		 * Note that it's assumed that the GetDelta function is called once every
		 * timer_interval milliseconds. It's up to the timer to make sure that
		 * there's no drift.
		 */
		struct Cycles {
			void Setup(std::uint64_t cycles_per_second, unsigned int timer_interval);
			void Reset();
			std::uint64_t GetDelta();
            std::uint64_t GetDelta(unsigned elapsedMs);
			std::uint64_t ticks_now, cycles_emulated, cycles_per_second;
            std::uint64_t pending=0; // unfinished native clock batch (whole cycles)
			unsigned int timer_interval;
		} cycles;
	private:
		std::unique_ptr<Chipset> chipset_owner;
	public:
		/**
		 * A reference to the emulator chipset. This object holds all CPU, MMU, memory and
		 * peripheral state. The emulator interfaces with the chipset by issuing interrupts
		 * and rendering the screen buffer. It may also read internal state for testing purposes.
		 */
		Chipset& chipset;

		float BatteryVoltage, SolarPanelVoltage;
		QrCodeCapture qr_code;

		bool Running();
		void HandleMemoryError();
		void Shutdown();
		void Tick();
		unsigned int GetCyclesPerSecond();
		void SetClockSpeed(float speed);
		bool GetPaused();
		void SetPaused(bool paused);
		void RequestStep();
		std::string GetModelFilePath(std::string relative_path) const;
		bool HasModelResource(const std::string& name) const;
		std::vector<std::uint8_t> ReadModelResource(const std::string& name) const;
		void WriteModelSessionResource(const std::string& name, const std::vector<std::uint8_t>& data);
		bool IsMemoryModel() const { return static_cast<bool>(model_resources); }

		friend class CPU;
		friend class MMU;
	};
} // namespace casioemu
