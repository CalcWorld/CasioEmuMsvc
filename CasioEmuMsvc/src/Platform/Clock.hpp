#pragma once
#include <chrono>
#include <cstdint>
#include <thread>

namespace casioemu::platform {
	inline uint64_t Milliseconds() {
		using Clock = std::chrono::steady_clock;
		static const auto origin = Clock::now();
		return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - origin).count();
	}

	inline void SleepMs(unsigned ms) {
		std::this_thread::sleep_for(std::chrono::milliseconds(ms));
	}
}
