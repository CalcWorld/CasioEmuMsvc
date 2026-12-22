#pragma once
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace casioemu::desktop {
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
    std::vector<Ptr> childrenOf(Handle parent) const {
        std::vector<Ptr> children;
        for (auto& [_,w]:windows)
            if (w->parent==parent) children.push_back(w);
        return children;
    }
};
}
