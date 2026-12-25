#pragma once
#include "Log.hpp"
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>

namespace casioemu::logger {
enum class Process { Desktop, Headless, Worker };

// Lives across service generations, not just one HTTP listener.
class Session {
public:
    Session(Process process,const std::map<std::string,std::string>& args,
            const std::filesystem::path& workingDirectory={}) noexcept;
    ~Session();
    Session(const Session&)=delete;
    Session& operator=(const Session&)=delete;
};

// Absolute directory assigned to the current host (also inherited by workers).
std::filesystem::path SessionDirectory();
// Called by the native process waiter after observing an actual worker exit.
void WorkerExited(const std::filesystem::path& directory,const std::string& instance,unsigned long pid) noexcept;
bool OpenLogDirectory() noexcept;
struct Export {
    std::shared_ptr<std::istream> file;
    size_t size=0;
};
// Snapshot only application diagnostic records, never arbitrary named files.
Export ExportLogs();
// GUI-subsystem executables attach to an existing invoking console, not a new
// window. Redirected standard handles remain redirected.
void AttachHeadlessConsole() noexcept;
}
