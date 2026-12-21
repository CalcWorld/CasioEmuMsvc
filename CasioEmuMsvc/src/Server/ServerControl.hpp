#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <string>

namespace casioemu::server {
struct ServerControl {
    std::atomic<bool> stopping{false};
    std::function<void()> ready;
    std::string selected;
    int width=0, height=0;
    std::mutex mutex;
    std::function<void(const std::string&)> closeInstance;
};
}
