#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
#include "ModelShortcut.hpp"
#include "../Ext/SysDialog.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace casioemu::desktop {
namespace fs = std::filesystem;
namespace {
#ifdef _WIN32
// IPC requests run on worker threads. ImGui may already have initialized COM.
struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

fs::path desktopFolder() {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &raw))) return {};
    fs::path folder(raw);
    CoTaskMemFree(raw);
    return folder;
}
#else
fs::path desktopFolder() {
    if (auto dir = std::getenv("XDG_DESKTOP_DIR"); dir && *dir) return dir;
    if (auto pipe = popen("xdg-user-dir DESKTOP 2>/dev/null", "r")) {
        char line[4096]{};
        auto got = std::fgets(line, sizeof(line), pipe);
        if (pclose(pipe) == 0 && got && line[0] == '/') {
            std::string dir(line);
            return dir.substr(0, dir.find('\n'));
        }
    }
    if (auto home = std::getenv("HOME")) return fs::path(home) / "Desktop";
    return {};
}

// Desktop Entry parsing unescapes strings before interpreting Exec quoting.
std::string escape(const std::string& value, bool exec = false) {
    std::string out;
    for (char c : value) {
        if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\\') out += exec ? "\\\\\\\\" : "\\\\";
        else if (exec && c == '%') out += "%%";
        else {
            if (exec && (c == '"' || c == '$' || c == '\x60')) out += "\\\\";
            out += c;
        }
    }
    return out;
}
#endif
}

std::string PickShortcutIcon() {
#ifdef _WIN32
    Apartment com;
#endif
    std::string result;
    SystemDialogs::OpenFileDialog([&](const fs::path& path) {
        auto text = path.u8string();
        result.assign(text.begin(), text.end());
    });
    return result;
}

#ifdef _WIN32
bool RevealModel(const fs::path& folder) {
    Apartment com;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}
#endif

bool CreateDesktopShortcut(const fs::path& model, const std::string& name, const std::string& icon) {
    if (name.empty() || name.size() > 240 || name.back() == '.' || name.back() == ' ' ||
        name.find_first_of("\\/:*?\"<>|") != name.npos ||
        std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; })) return false;
    if (!fs::is_directory(model) || icon.find('\0') != icon.npos) return false;
    fs::path image;
    if (!icon.empty()) {
        image = fs::absolute(fs::u8path(icon));
        if (!fs::is_regular_file(image)) return false;
    }
#ifdef _WIN32
    Apartment com;
#endif
    auto dir = desktopFolder();
    if (!dir.is_absolute()) return false;
    fs::create_directories(dir);
    auto file = dir / fs::u8path(name);
#ifdef _WIN32
    file += L".lnk";
    if (fs::exists(fs::symlink_status(file))) return false;
    wchar_t exe[32768];
    auto size = GetModuleFileNameW(nullptr, exe, 32768);
    if (!size || size == 32768) return false;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> persist;
    auto args = L"\"model=" + fs::absolute(model).wstring() + L"\"";
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
        SUCCEEDED(link->SetPath(exe)) && SUCCEEDED(link->SetArguments(args.c_str())) &&
        SUCCEEDED(link->SetWorkingDirectory(fs::path(exe).parent_path().c_str())) &&
        (image.empty() || SUCCEEDED(link->SetIconLocation(image.c_str(), 0))) &&
        SUCCEEDED(link.As(&persist)) && SUCCEEDED(persist->Save(file.c_str(), TRUE));
#else
    file += ".desktop";
    auto exe = fs::canonical("/proc/self/exe");
    auto entry = "[Desktop Entry]\nType=Application\nName=" + escape(name) +
        "\nExec=\"" + escape(exe.string(), true) + "\" \"model=" + escape(fs::absolute(model).string(), true) +
        "\"\nPath=" + escape(exe.parent_path().string()) + "\n";
    if (!image.empty()) entry += "Icon=" + escape(image.string()) + "\n";
    entry += "Terminal=false\nCategories=Game;Emulator;\n";
    int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0755);
    if (fd < 0) return false;
    auto bytes = write(fd, entry.data(), entry.size());
    if (close(fd) == 0 && bytes == static_cast<ssize_t>(entry.size())) return true;
    fs::remove(file);
    return false;
#endif
}
}
#endif
