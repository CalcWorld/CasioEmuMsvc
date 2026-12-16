#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>
#include <string>

namespace casioemu {
struct UpdateInfo {
	std::string tag;
	std::string url;
	std::string title;
	std::string notes;
};

class UpdateChecker {
public:
	UpdateChecker();
	~UpdateChecker();
	void Start();
	bool Ready() const;
	UpdateInfo TakeResult(bool honorDesktopDismissal = true);
	void DismissForToday(const std::string& tag) const;
private:
	struct State { std::mutex mutex; UpdateInfo result; std::chrono::steady_clock::time_point startedAt{}; std::chrono::steady_clock::duration validFor{}; std::atomic<bool> ready{false}; };
	std::shared_ptr<State> state_;
	std::atomic<bool> started_{false};
};
}
