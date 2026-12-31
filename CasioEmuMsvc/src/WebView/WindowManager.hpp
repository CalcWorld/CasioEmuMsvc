#pragma once
#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace casioemu::desktop {
// Applies to the embedded browser only, independent of the emulator debugger.
#ifdef NDEBUG
inline constexpr bool enableWebInspector=false;
#else
inline constexpr bool enableWebInspector=true;
#endif

enum class WindowKind { Launcher, Emulator, Debugger, Child };

// Identity belongs to the window, not to its current document or history entry.
struct WindowTarget {
    WindowKind kind;
    std::string instance{};

    static WindowTarget local(std::wstring_view path) {
        auto route=path.substr(0,path.find_first_of(L"?#"));
        if (route==L"/") return {WindowKind::Launcher};
        if (route==L"/emu/" || route==L"/debugger/") {
            auto pos=path.find(L'#');
            if (pos==path.npos) pos=path.find(L'?');
            if (pos!=path.npos) {
                auto params=path.substr(pos+1);
                if (params.starts_with(L"?")) params.remove_prefix(1);
                while (!params.empty()) {
                    auto end=params.find(L'&');
                    auto field=params.substr(0,end);
                    if (field.starts_with(L"id=")) {
                        auto id=field.substr(3);
                        if (!id.empty() && id.size()<=20 && id.find_first_not_of(L"0123456789")==id.npos) {
                            WindowTarget target{route==L"/emu/"?WindowKind::Emulator:WindowKind::Debugger};
                            for (auto digit:id) target.instance.push_back(static_cast<char>(digit));
                            return target;
                        }
                        break;
                    }
                    if (end==params.npos) break;
                    params.remove_prefix(end+1);
                }
            }
        }
        return {WindowKind::Child};
    }
    bool followsOpener() const { return kind==WindowKind::Debugger || kind==WindowKind::Child; }
    bool operator==(const WindowTarget&) const = default;
};

enum class CloseReason { Requested, Failure, Shutdown };
enum class CloseAction { None, StopInstance, ShowLauncher };

struct WindowState {
    using Clock=std::chrono::steady_clock;
    WindowTarget target;
    bool stopOnClose=false;
    std::optional<Clock::time_point> lastRecovery;

    explicit WindowState(WindowTarget target={WindowKind::Child}) : target(std::move(target)) {}

    // Only a confirmed/requested close of the launcher quits the desktop host.
    // Failures and shutdown teardown never take this request path.
    bool quitsOnRequestedClose() const { return target.kind==WindowKind::Launcher; }

    bool retryRenderer(Clock::time_point now=Clock::now()) {
        if (target.kind==WindowKind::Child ||
            (lastRecovery && now-*lastRecovery<=std::chrono::seconds(10))) return false;
        lastRecovery=now;
        return true;
    }

    bool setClosePreference(std::string_view command) {
        if (command=="emu-stop-on-close") stopOnClose=true;
        else if (command=="emu-keep-on-close") stopOnClose=false;
        else return false;
        return true;
    }
};

inline bool applicationPath(std::string_view path) {
    path=path.substr(0,path.find_first_of("?#"));
    return path=="/" || path=="/index.html" || path=="/emu" || path=="/emu/" ||
        path=="/debugger" || path=="/debugger/";
}

template<class Handle, class Window>
struct WindowManager {
    using Ptr=std::shared_ptr<Window>;
    std::map<Handle,Ptr> windows;

    Ptr findTarget(const WindowTarget& target) const {
        if (target.kind!=WindowKind::Child)
            for (auto& [_,w]:windows)
                if (w->target==target) return w;
        return {};
    }
    bool hasEmulator() const {
        return std::any_of(windows.begin(),windows.end(),[](const auto& item) {
            return item.second->target.kind==WindowKind::Emulator;
        });
    }
    // Evaluate after removing the window. A failed view never owns the worker.
    CloseAction afterClose(const WindowState& window,CloseReason reason) const {
        if (reason==CloseReason::Shutdown || window.target.kind!=WindowKind::Emulator)
            return CloseAction::None;
        if (reason==CloseReason::Requested && window.stopOnClose) return CloseAction::StopInstance;
        return hasEmulator()?CloseAction::None:CloseAction::ShowLauncher;
    }
    std::vector<Ptr> childrenOf(Handle parent) const {
        std::vector<Ptr> children;
        for (auto& [_,w]:windows)
            if (w->parent==parent) children.push_back(w);
        return children;
    }
};
}
