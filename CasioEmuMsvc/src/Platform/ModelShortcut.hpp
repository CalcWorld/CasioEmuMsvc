#pragma once
#include <filesystem>
#include <string>

namespace casioemu::desktop {
bool CreateDesktopShortcut(const std::filesystem::path& model, const std::string& name, const std::string& icon);
std::string PickShortcutIcon();
#ifdef _WIN32
bool RevealModel(const std::filesystem::path& folder);
#endif
}
