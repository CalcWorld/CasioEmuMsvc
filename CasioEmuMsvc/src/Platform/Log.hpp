#pragma once
#include <string_view>

namespace casioemu::logger {
enum class Level { Debug, Info, Warn, Error, Critical };

// Application diagnostics, including the existing instruction/register/command
// values and model/version metadata. Never log credentials, passwords, online
// approval parameters, private absolute paths or whole RAM/Flash dumps.
// Be careful with arbitrary third-party errors: they may include secrets.
void Write(Level level, const char* module, std::string_view message) noexcept;
void Print(Level level, const char* module, const char* format, ...) noexcept;

template<class... Args> void Debug(const char* module, const char* format, Args... args) noexcept {
#ifndef NDEBUG
    Print(Level::Debug,module,format,args...);
#endif
}
template<class... Args> void Info(const char* module, const char* format, Args... args) noexcept {
    Print(Level::Info,module,format,args...);
}
template<class... Args> void Warn(const char* module, const char* format, Args... args) noexcept {
    Print(Level::Warn,module,format,args...);
}
template<class... Args> void Error(const char* module, const char* format, Args... args) noexcept {
    Print(Level::Error,module,format,args...);
}
template<class... Args> void Critical(const char* module, const char* format, Args... args) noexcept {
    Print(Level::Critical,module,format,args...);
}
}
