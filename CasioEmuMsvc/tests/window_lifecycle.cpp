// c++ -std=c++20 CasioEmuMsvc/tests/window_lifecycle.cpp -o /tmp/window-lifecycle
#include "../src/WebView/WindowManager.hpp"
#include <cassert>

using namespace casioemu::desktop;
using namespace std::chrono_literals;

int main() {
    WindowManager<int,WindowState> manager;
    WindowState launcher({WindowKind::Launcher});
    WindowState emulator({WindowKind::Emulator,"1"});
    WindowState debugger({WindowKind::Debugger,"1"});
    WindowState child;
    // The accepted launcher request exits the host, not individual windows.
    assert(launcher.quitsOnRequestedClose());
    assert(!emulator.quitsOnRequestedClose() && !debugger.quitsOnRequestedClose() && !child.quitsOnRequestedClose());
    assert(manager.afterClose(launcher,CloseReason::Failure)==CloseAction::None);
    assert(manager.afterClose(launcher,CloseReason::Shutdown)==CloseAction::None);
    const auto start=WindowState::Clock::time_point{};
    assert(emulator.retryRenderer(start));
    assert(!emulator.retryRenderer(start+10s));
    assert(debugger.retryRenderer(start+1s));
    assert(!child.retryRenderer(start));
    assert(emulator.retryRenderer(start+11s));

    // The closing window has already been removed from the manager.
    assert(manager.afterClose(emulator,CloseReason::Requested)==CloseAction::ShowLauncher);
    assert(emulator.setClosePreference("emu-stop-on-close"));
    assert(!emulator.quitsOnRequestedClose());
    assert(manager.afterClose(emulator,CloseReason::Requested)==CloseAction::StopInstance);
    assert(manager.afterClose(emulator,CloseReason::Failure)==CloseAction::ShowLauncher);
    assert(manager.afterClose(emulator,CloseReason::Shutdown)==CloseAction::None);
    assert(manager.afterClose(debugger,CloseReason::Failure)==CloseAction::None);
    manager.windows[2]=std::make_shared<WindowState>(WindowTarget{WindowKind::Emulator,"2"});
    assert(manager.afterClose(emulator,CloseReason::Failure)==CloseAction::None);
    assert(manager.afterClose(emulator,CloseReason::Requested)==CloseAction::StopInstance);
    assert(emulator.setClosePreference("emu-keep-on-close"));
    assert(manager.afterClose(emulator,CloseReason::Requested)==CloseAction::None);
}
