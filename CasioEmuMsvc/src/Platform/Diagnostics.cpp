#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Diagnostics.hpp"
#include <git_info.h>
#include <algorithm>
#include <array>
#include <optional>
#include <streambuf>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <functional>
#include <set>
#include <thread>
#include <vector>
#include <stdexcept>

#if !defined(__EMSCRIPTEN__)
#define SPDLOG_PREVENT_CHILD_FD
#ifdef _WIN32
#define SPDLOG_WCHAR_FILENAMES
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#ifdef _MSC_VER
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"ole32.lib")
#endif
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <spawn.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/syscall.h>
#include <linux/fs.h>
#endif
#include <cerrno>
extern char** environ;
#endif
#include <spdlog/logger.h>
#include <spdlog/sinks/stdout_sinks.h>
#ifdef __ANDROID__
#include <spdlog/sinks/android_sink.h>
#else
#include <spdlog/sinks/base_sink.h>
#endif
#endif

namespace casioemu::logger {
namespace fs=std::filesystem;
namespace {
constexpr size_t messageBytes=2048;
constexpr size_t rotateBytes=5*1024*1024, historyFiles=3, completedSessions=3;
constexpr size_t exportBytes=8*1024*1024;
constexpr const char* pattern="%Y-%m-%d %H:%M:%S.%e [%l] [casioemu] %v";
const char* levelName(Level level) {
    switch(level) {
    case Level::Debug:return "debug";case Level::Info:return "info";
    case Level::Warn:return "warning";case Level::Error:return "error";
    default:return "critical";
    }
}
bool digits(std::string_view text,size_t max=20) {
    return !text.empty() && text.size()<=max && text.find_first_not_of("0123456789")==text.npos;
}
std::string oneLine(std::string_view text) {
    std::string out(text.substr(0,messageBytes));
    while(!out.empty() && (out.back()=='\n'||out.back()=='\r'))out.pop_back();
    for(auto& c:out)if(static_cast<unsigned char>(c)<32 || c==127)c=' ';
    return out;
}
#if !defined(__EMSCRIPTEN__)
spdlog::level::level_enum spdLevel(Level level) {
    switch(level) {
    case Level::Debug:return spdlog::level::debug;case Level::Info:return spdlog::level::info;
    case Level::Warn:return spdlog::level::warn;case Level::Error:return spdlog::level::err;
    default:return spdlog::level::critical;
    }
}
void configure(spdlog::logger& log) {
#ifdef NDEBUG
    log.set_level(spdlog::level::info);
#else
    log.set_level(spdlog::level::debug);
#endif
    log.set_pattern(pattern);
    log.flush_on(spdlog::level::debug);
    // A missing/full disk must not throw through emulator input or core loops.
    log.set_error_handler([](const std::string&){std::fputs("[CasioEmu] Diagnostic output unavailable.\n",stderr);});
}
#endif

#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
using namespace std::chrono_literals;
bool realDirectory(const fs::path& path) {
    std::error_code ec;
    if(!fs::is_directory(fs::symlink_status(path,ec))||ec)return false;
#ifdef _WIN32
    auto attributes=GetFileAttributesW(path.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return true;
#endif
}
std::string filename(const fs::path& path) {
    auto u=path.filename().u8string();
    return {u.begin(),u.end()};
}
unsigned long processId() {
#ifdef _WIN32
    return GetCurrentProcessId();
#else
    return static_cast<unsigned long>(getpid());
#endif
}
// All generated session and writer names are numeric/ASCII, never model paths.
bool sessionName(std::string_view name) {
    if(!name.starts_with("session-"))return false;
    name.remove_prefix(8);
    const auto a=name.find('-'),b=a==name.npos?name.npos:name.find('-',a+1);
    return a==16 && b!=name.npos && digits(name.substr(0,a),16) &&
        digits(name.substr(a+1,b-a-1)) && digits(name.substr(b+1),10);
}
bool writerName(std::string_view name) {
    if(name=="host")return true;
    if(!name.starts_with("worker-"))return false;
    name.remove_prefix(7);
    auto split=name.find('-');
    if(split==name.npos || (!digits(name.substr(0,split))&&name.substr(0,split)!="unknown"))return false;
    auto pid=name.substr(split+1);auto suffix=pid.find('-');
    return digits(pid.substr(0,suffix)) && (suffix==pid.npos || digits(pid.substr(suffix+1),10));
}

// Separate OS leases protect log retention and briefly freeze rotations while
// snapshot file handles are opened. No model is locked by this mechanism.
class Lease {
#ifdef _WIN32
    HANDLE handle=INVALID_HANDLE_VALUE;
#else
    int handle=-1;
#endif
    bool held=false;
public:
    explicit Lease(const fs::path& path,bool create) {
#ifdef _WIN32
        handle=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
            create?OPEN_ALWAYS:OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(handle!=INVALID_HANDLE_VALUE) {
            BY_HANDLE_FILE_INFORMATION info{};
            if(!GetFileInformationByHandle(handle,&info) || info.nNumberOfLinks!=1 ||
                info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) {
                CloseHandle(handle);handle=INVALID_HANDLE_VALUE;
            }
        }
#else
        handle=open(path.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK|(create?O_CREAT:0),0600);
        if(handle>=0) {
            struct stat info{};
            if(fstat(handle,&info)||!S_ISREG(info.st_mode)||info.st_nlink!=1) {close(handle);handle=-1;}
        }
#endif
    }
    Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
    ~Lease(){
        unlock();
#ifdef _WIN32
        if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);
#else
        if(handle>=0)close(handle);
#endif
    }
    bool lock(bool exclusive,std::chrono::milliseconds wait=0ms) {
        if(held)return false;
#ifdef _WIN32
        if(handle==INVALID_HANDLE_VALUE)return false;
#else
        if(handle<0)return false;
#endif
        auto deadline=std::chrono::steady_clock::now()+wait;
        do {
#ifdef _WIN32
            OVERLAPPED offset{};
            held=LockFileEx(handle,LOCKFILE_FAIL_IMMEDIATELY|(exclusive?LOCKFILE_EXCLUSIVE_LOCK:0),
                0,1,0,&offset)!=FALSE;
#else
            held=flock(handle,(exclusive?LOCK_EX:LOCK_SH)|LOCK_NB)==0;
#endif
            if(held)return true;
            if(std::chrono::steady_clock::now()>=deadline)return false;
            std::this_thread::sleep_for(2ms);
        }while(true);
    }
    void unlock() noexcept {
        if(!held)return;
#ifdef _WIN32
        OVERLAPPED offset{};UnlockFileEx(handle,0,1,0,&offset);
#else
        flock(handle,LOCK_UN);
#endif
        held=false;
    }
};
struct Unlock {
    Lease& lease;
    ~Unlock(){lease.unlock();}
};
// An inactive group's creation time is not its exit time. A marker is
// created exactly once when normal shutdown or a waiter observes completion.
// If a process crashed without either, the first exclusive-lease observation
// records discovery time rather than incorrectly sorting by its startup.
std::optional<fs::file_time_type> completedAt(const fs::path& marker) {
    Lease seen(marker,true);
    if(!seen.lock(true))return {};
    std::error_code ec;
    const auto time=fs::last_write_time(marker,ec);
    return ec?std::nullopt:std::optional<fs::file_time_type>(time);
}
void cleanupWorkers(const fs::path& directory) noexcept;
std::vector<fs::path> completedSessionsLocked(const fs::path& root) {
    std::vector<std::pair<fs::file_time_type,fs::path>> sorted;
    std::error_code ec;
    for(fs::directory_iterator it(root,ec),end;!ec&&it!=end;it.increment(ec)) {
        const auto dir=it->path();
        if(!sessionName(filename(dir))||!realDirectory(dir))continue;
        Lease active(dir/".active",false);
        if(!active.lock(true))continue;
        if(auto completed=completedAt(dir/".completed")) {
            // A host and several orphaned workers may all have crashed
            // without any destructor or surviving waiter. Once the whole
            // session is inactive, also bound its now-completed groups.
            cleanupWorkers(dir);
            sorted.emplace_back(*completed,dir);
        }
    }
    std::sort(sorted.begin(),sorted.end(),std::greater<>());
    std::vector<fs::path> dirs;
    for(auto& [time,dir]:sorted)dirs.push_back(std::move(dir));
    return dirs;
}
void cleanupLocked(const fs::path& root) {
    auto finished=completedSessionsLocked(root);
    // The root coordination lock prevents a new worker from acquiring an
    // inactive session after its exclusive lease has been checked.
    for(size_t i=completedSessions;i<finished.size();++i){
        std::error_code ec;fs::remove_all(finished[i],ec);
    }
}
void cleanup(const fs::path& root) noexcept {
    try {
        if(root.empty()||!realDirectory(root))return;
        Lease guard(root/".sessions",true);
        if(guard.lock(true,500ms))cleanupLocked(root);
    } catch(...) {}
}

std::vector<fs::path> logRoots(const fs::path& workingDirectory) {
    std::vector<fs::path> roots;
    std::error_code ec;
    auto preferred=fs::absolute(workingDirectory.empty()?fs::path("logs"):workingDirectory/"logs",ec);
    if(!ec)roots.push_back(preferred.lexically_normal());
    fs::path fallback;
#ifdef _WIN32
    if(auto local=_wgetenv(L"LOCALAPPDATA");local&&*local)
        fallback=fs::path(local)/"CasioEmu"/"logs";
#elif defined(__APPLE__)
    if(auto home=std::getenv("HOME");home&&*home)
        fallback=fs::path(home)/"Library"/"Application Support"/"CasioEmu"/"logs";
#else
    if(auto stateHome=std::getenv("XDG_STATE_HOME");stateHome&&fs::path(stateHome).is_absolute())
        fallback=fs::path(stateHome)/"casioemu"/"logs";
    else if(auto home=std::getenv("HOME");home&&*home)
        fallback=fs::path(home)/".local"/"state"/"casioemu"/"logs";
#endif
    if(fallback.is_absolute()&&std::find(roots.begin(),roots.end(),fallback)==roots.end())
        roots.push_back(fallback.lexically_normal());
    return roots;
}
// Only newly-created per-process directories are private; do not change
// the permissions of the caller's existing working directory or log root.
bool createPrivateDirectory(const fs::path& path) {
#ifdef _WIN32
    if(CreateDirectoryW(path.c_str(),nullptr))return true;
    if(GetLastError()==ERROR_ALREADY_EXISTS)return false;
#else
    if(::mkdir(path.c_str(),0700)==0)return true;
    if(errno==EEXIST)return false;
#endif
    throw std::runtime_error("diagnostic directory unavailable");
}
bool absent(const fs::path& path) {
    std::error_code ec;
    // Unlike exists(), this also detects dangling symbolic links.
    return fs::symlink_status(path,ec).type()==fs::file_type::not_found;
}
fs::path logPath(const fs::path& directory,const std::string& stem,size_t index=0) {
    return directory/(stem+(index?"."+std::to_string(index):"")+".log");
}
bool freeWriterStem(const fs::path& directory,const std::string& stem) {
    if(!absent(directory/(stem+".active")) || !absent(directory/(stem+".lck")) ||
        !absent(directory/(stem+".completed")))return false;
    for(size_t i=0;i<=historyFiles;++i)if(!absent(logPath(directory,stem,i)))return false;
    return true;
}
struct HostLogDirectory {
    fs::path root,directory;
    std::unique_ptr<Lease> active;
};
HostLogDirectory createHostDirectory(const fs::path& workingDirectory) {
    for(auto& root:logRoots(workingDirectory))try {
        fs::create_directories(root);
        if(!realDirectory(root))continue;
        Lease coordinate(root/".sessions",true);
        if(!coordinate.lock(true,500ms))continue;
        auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        char stamp[32];std::snprintf(stamp,sizeof(stamp),"%016llu",static_cast<unsigned long long>(now));
        for(unsigned i=0;i<100;++i) {
            auto dir=root/(std::string("session-")+stamp+"-"+std::to_string(processId())+"-"+std::to_string(i));
            if(!createPrivateDirectory(dir))continue;
            auto active=std::make_unique<Lease>(dir/".active",true);
            if(!active->lock(false)){
                active.reset();
                std::error_code e;
                fs::remove(dir/".active",e);fs::remove(dir,e);
                break;
            }
            cleanupLocked(root);
            return {root,std::move(dir),std::move(active)};
        }
    } catch(...) { /* Try the platform's per-user data directory. */ }
    throw std::runtime_error("log session unavailable");
}

// Whole worker groups are bounded independently of a long-lived host. Like
// sessions, a group with a live worker is never removed.
void cleanupWorkersLocked(const fs::path& directory) {
    struct Completed { std::string name; fs::file_time_type time; };
    std::vector<Completed> finished;
    std::error_code ec;
    for(fs::directory_iterator it(directory,ec),end;!ec&&it!=end;it.increment(ec)) {
        auto name=filename(it->path());
        if(!name.starts_with("worker-")||!name.ends_with(".active"))continue;
        name.resize(name.size()-7);
        if(!writerName(name))continue;
        Lease active(it->path(),false);
        if(!active.lock(true))continue;
        if(auto completed=completedAt(directory/(name+".completed")))
            finished.push_back({name,*completed});
    }
    std::sort(finished.begin(),finished.end(),[](const auto& a,const auto& b){
        return a.time!=b.time?a.time>b.time:a.name>b.name;
    });
    for(size_t i=completedSessions;i<finished.size();++i) {
        const auto& stem=finished[i].name;
        bool removed=true;
        for(size_t j=0;j<=historyFiles;++j) {
            std::error_code e;
            fs::remove(directory/(stem+(j?"."+std::to_string(j):"")+".log"),e);
            removed&=!e;
        }
        std::error_code e;
        if(removed)fs::remove(directory/(stem+".lck"),e);
        if(removed&&!e)fs::remove(directory/(stem+".completed"),e);
        if(removed&&!e)fs::remove(directory/(stem+".active"),e);
    }
}
void cleanupWorkers(const fs::path& directory) noexcept {
    try {
        if(directory.empty()||!realDirectory(directory))return;
        Lease guard(directory/".workers",false);
        if(guard.lock(true,500ms))cleanupWorkersLocked(directory);
    } catch(...) {}
}

struct FileIdentity {
#ifdef _WIN32
    DWORD volume=0;
    uint64_t index=0;
#else
    dev_t device=0;
    ino_t inode=0;
#endif
    bool operator==(const FileIdentity&) const=default;
};
#ifdef _WIN32
FileIdentity identityOf(const BY_HANDLE_FILE_INFORMATION& info) {
    return {info.dwVolumeSerialNumber,(uint64_t(info.nFileIndexHigh)<<32)|info.nFileIndexLow};
}
#else
FileIdentity identityOf(const struct stat& info) {return {info.st_dev,info.st_ino};}
#endif

// Never open an existing output file for append or truncation. spdlog's
// ordinary rotating file helper reopens by pathname (including a truncating
// open during rotation); an exclusive native handle prevents a stale name,
// a link, or a concurrent creation from redirecting even the first write.
class NativeWriter {
    std::FILE* file=nullptr;
public:
    FileIdentity identity{};
    size_t size=0;
    explicit NativeWriter(const fs::path& path) {
#ifdef _WIN32
        auto handle=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(handle==INVALID_HANDLE_VALUE) {
            const auto err=GetLastError();
            if(err==ERROR_FILE_EXISTS||err==ERROR_ALREADY_EXISTS)return;
            throw std::runtime_error("diagnostic file unavailable");
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if(!GetFileInformationByHandle(handle,&info)||info.nNumberOfLinks!=1||
            info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)){
            CloseHandle(handle);throw std::runtime_error("invalid diagnostic file");
        }
        identity=identityOf(info);
        const int fd=_open_osfhandle(reinterpret_cast<intptr_t>(handle),_O_WRONLY|_O_BINARY|_O_NOINHERIT);
        if(fd<0){CloseHandle(handle);throw std::runtime_error("diagnostic file unavailable");}
        file=_fdopen(fd,"wb");
        if(!file)_close(fd);
#else
        const int fd=::open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd<0) {
            if(errno==EEXIST||errno==ELOOP)return;
            throw std::runtime_error("diagnostic file unavailable");
        }
        struct stat info{};
        if(fstat(fd,&info)||!S_ISREG(info.st_mode)||info.st_nlink!=1){
            ::close(fd);throw std::runtime_error("invalid diagnostic file");
        }
        identity=identityOf(info);
        file=fdopen(fd,"wb");
        if(!file)::close(fd);
#endif
        if(!file)throw std::runtime_error("diagnostic file unavailable");
    }
    NativeWriter(const NativeWriter&)=delete;NativeWriter& operator=(const NativeWriter&)=delete;
    ~NativeWriter(){if(file)std::fclose(file);}
    bool valid() const{return file!=nullptr;}
    void write(const char* bytes,size_t count) {
        if(!file||std::fwrite(bytes,1,count,file)!=count)throw std::runtime_error("diagnostic write failed");
        size+=count;
    }
    void put(char c){write(&c,1);}
    NativeWriter& operator<<(std::string_view text){write(text.data(),text.size());return *this;}
    void flush(){if(!file||std::fflush(file))throw std::runtime_error("diagnostic flush failed");}
    void finish(){
        flush();
        auto* old=file;file=nullptr;
        if(std::fclose(old))throw std::runtime_error("diagnostic close failed");
    }
};

struct SafeReader {
#ifdef _WIN32
    HANDLE handle=INVALID_HANDLE_VALUE;
#else
    int handle=-1;
#endif
    uint64_t size=0;
    bool valid=false;
    FileIdentity identity{};
    explicit SafeReader(const fs::path& path) {
#ifdef _WIN32
        handle=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if(handle==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(handle,&info)||info.nNumberOfLinks!=1||
            info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return;
        size=(uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
        identity=identityOf(info);
#else
        handle=open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
        struct stat info{};
        if(handle<0||fstat(handle,&info)||!S_ISREG(info.st_mode)||info.st_nlink!=1||info.st_size<0)return;
        size=static_cast<uint64_t>(info.st_size);
        identity=identityOf(info);
#endif
        valid=true;
    }
    SafeReader(const SafeReader&)=delete;SafeReader& operator=(const SafeReader&)=delete;
    ~SafeReader(){
#ifdef _WIN32
        if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);
#else
        if(handle>=0)close(handle);
#endif
    }
    size_t read(uint64_t offset,char* dst,size_t count) const {
#ifdef _WIN32
        LARGE_INTEGER where{};where.QuadPart=static_cast<LONGLONG>(offset);
        DWORD bytes=0;
        if(!SetFilePointerEx(handle,where,nullptr,FILE_BEGIN)||
            !ReadFile(handle,dst,static_cast<DWORD>(count),&bytes,nullptr))return 0;
        return bytes;
#else
        auto n=pread(handle,dst,count,static_cast<off_t>(offset));
        return n>0?static_cast<size_t>(n):0;
#endif
    }
};
// Rotation must not overwrite a new entry created at the destination
// between our identity check and the move. Use the native no-replace move
// where available, with an atomic no-replace hard-link fallback on old POSIX
// filesystems. Neither operation follows a symlink to write its target.
void renameHistory(const fs::path& source,const fs::path& destination) {
#ifdef _WIN32
    if(MoveFileExW(source.c_str(),destination.c_str(),0))return;
    throw std::runtime_error("diagnostic rotation failed");
#else
#if defined(__linux__) && defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
    if(syscall(SYS_renameat2,AT_FDCWD,source.c_str(),AT_FDCWD,destination.c_str(),RENAME_NOREPLACE)==0)return;
    if(errno!=ENOSYS&&errno!=EINVAL&&errno!=EOPNOTSUPP&&errno!=ENOTSUP)
        throw std::runtime_error("diagnostic rotation failed");
#elif defined(__APPLE__) && defined(RENAME_EXCL)
    if(renamex_np(source.c_str(),destination.c_str(),RENAME_EXCL)==0)return;
    if(errno!=ENOSYS&&errno!=EINVAL&&errno!=EOPNOTSUPP&&errno!=ENOTSUP)
        throw std::runtime_error("diagnostic rotation failed");
#endif
    if(linkat(AT_FDCWD,source.c_str(),AT_FDCWD,destination.c_str(),0)||unlink(source.c_str()))
        throw std::runtime_error("diagnostic rotation failed");
#endif
}

// spdlog still supplies the logger, message formatting, levels, locks and
// sink dispatch. This small native file sink owns only the safe 5 MiB / 3
// history rotation: every new current is exclusive, never a path reopen.
class SecureRotatingSink final:public spdlog::sinks::base_sink<std::mutex> {
    fs::path directory;
    std::string stem;
    std::array<std::optional<FileIdentity>,historyFiles+1> identities{};
    std::unique_ptr<NativeWriter> current;
    bool matches(size_t i) const {
        auto path=logPath(directory,stem,i);
        if(!identities[i])return absent(path);
        SafeReader file(path);
        return file.valid && file.identity==*identities[i];
    }
    void rotate() {
        // All names must still refer to our own files, or be absent.
        // Renaming/removing a directory entry never follows its links.
        for(size_t i=0;i<=historyFiles;++i)
            if(!matches(i))throw std::runtime_error("unexpected diagnostic history");
        current->finish();current.reset();
        if(identities[historyFiles]) {
            if(!matches(historyFiles)||!fs::remove(logPath(directory,stem,historyFiles)))
                throw std::runtime_error("diagnostic rotation failed");
        }
        for(size_t i=historyFiles;i>0;--i) {
            if(identities[i-1]) {
                if(!absent(logPath(directory,stem,i))||!matches(i-1))
                    throw std::runtime_error("unexpected diagnostic history");
                renameHistory(logPath(directory,stem,i-1),logPath(directory,stem,i));
                SafeReader moved(logPath(directory,stem,i));
                if(!moved.valid||moved.identity!=*identities[i-1])
                    throw std::runtime_error("unexpected diagnostic history");
            }
            identities[i]=identities[i-1];
        }
        auto next=std::make_unique<NativeWriter>(logPath(directory,stem));
        if(!next->valid())throw std::runtime_error("diagnostic filename already exists");
        identities[0]=next->identity;current=std::move(next);
    }
    void sink_it_(const spdlog::details::log_msg& message) override {
        if(!current)return;
        try {
            spdlog::memory_buf_t formatted;
            formatter_->format(message,formatted);
            if(current->size+formatted.size()>rotateBytes)rotate();
            current->write(formatted.data(),formatted.size());
        }catch(...){current.reset();throw;}
    }
    void flush_() override {
        if(!current)return;
        try{current->flush();}catch(...){current.reset();throw;}
    }
public:
    SecureRotatingSink(fs::path dir,std::string name,std::unique_ptr<NativeWriter> initial):
        directory(std::move(dir)),stem(std::move(name)),current(std::move(initial)) {
        identities[0]=current->identity;
    }
    // Called only with State::mutex held, which also serializes all logger
    // calls and rotation. A failing sink degrades to the existing terminal.
    bool available() const{return current!=nullptr;}
};

struct SnapshotFile {
    fs::path directory,path;
    size_t size=0;
    std::optional<FileIdentity> identity;
    ~SnapshotFile(){
        std::error_code ec;
        if(identity) {
            SafeReader file(path);
            if(file.valid&&file.identity==*identity)fs::remove(path,ec);
        }
        fs::remove(directory,ec);
    }
};
// The exported file's native read handle is also non-inheritable. A
// concurrently started worker cannot accidentally keep an unlinked 8 MiB
// snapshot alive through an inherited std::ifstream descriptor.
class SnapshotBuffer final:public std::streambuf {
    SafeReader reader;
    uint64_t offset=0;
    std::array<char,16384> data{};
    int_type underflow() override {
        if(gptr()&&gptr()<egptr())return traits_type::to_int_type(*gptr());
        if(offset>=reader.size)return traits_type::eof();
        auto n=reader.read(offset,data.data(),static_cast<size_t>((std::min)(uint64_t(data.size()),reader.size-offset)));
        if(!n)return traits_type::eof();
        offset+=n;setg(data.data(),data.data(),data.data()+n);
        return traits_type::to_int_type(*gptr());
    }
public:
    explicit SnapshotBuffer(const fs::path& path):reader(path){}
    bool valid(size_t size,const std::optional<FileIdentity>& identity) const {
        return identity&&reader.valid&&reader.size==size&&reader.identity==*identity;
    }
};
class SnapshotInput final:public std::istream {
    std::shared_ptr<SnapshotFile> snapshot;
    SnapshotBuffer buffer;
public:
    explicit SnapshotInput(std::shared_ptr<SnapshotFile> file):
        std::istream(nullptr),snapshot(std::move(file)),buffer(snapshot->path) {
        rdbuf(&buffer);
        if(!buffer.valid(snapshot->size,snapshot->identity))setstate(std::ios::failbit);
    }
};
#endif

struct State {
    std::mutex mutex;
    std::string instance="host";
    bool started=false;
#if !defined(__EMSCRIPTEN__)
    std::unique_ptr<spdlog::logger> terminal,file;
#endif
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    fs::path root,directory;
    std::unique_ptr<Lease> active,workerActive,writer;
    std::shared_ptr<SecureRotatingSink> fileSink;
    std::string workerStem;
    std::mutex exportMutex;
    std::weak_ptr<SnapshotFile> snapshot;
#endif
};
// No static destruction race with late SDK callbacks or worker reap threads.
State& state(){static State* s=new State;return *s;}
}

void Write(Level level,const char* module,std::string_view message) noexcept {
#ifdef NDEBUG
    if(level==Level::Debug)return;
#endif
    try {
        auto& s=state();
        std::lock_guard guard(s.mutex);
        auto text=oneLine(message);
#if !defined(__EMSCRIPTEN__)
        auto emit=[&](spdlog::logger& log){log.log(spdLevel(level),"[{}] [{}] {}",module,s.instance,text);};
        bool sent=false;
        if(s.terminal){emit(*s.terminal);sent=true;}
#if !defined(__ANDROID__)
        if(s.file && s.fileSink && s.fileSink->available() && s.writer && s.writer->lock(true,100ms)) {
            Unlock unlock{*s.writer};emit(*s.file);sent|=s.fileSink->available();
        }
#endif
        if(sent)return;
#endif
        std::fprintf(stderr,"[%s] [%s] [%s] %s\n",levelName(level),module,s.instance.c_str(),text.c_str());
    } catch(...) { /* Diagnostics must never interrupt emulation. */ }
}
void Print(Level level,const char* module,const char* format,...) noexcept {
#ifdef NDEBUG
    if(level==Level::Debug)return;
#endif
    char buffer[messageBytes+1]{};
    va_list args;va_start(args,format);
    auto size=std::vsnprintf(buffer,sizeof(buffer),format,args);
    va_end(args);
    if(size>=0)Write(level,module,std::string_view(buffer,(std::min)(size,int(messageBytes))));
}

Session::Session(Process process,const std::map<std::string,std::string>& args,const fs::path& workingDirectory) noexcept {
    auto& s=state();
    try {
        std::lock_guard guard(s.mutex);
        s.started=true;
#if !defined(__EMSCRIPTEN__)
        bool terminal=process==Process::Headless;
#ifndef NDEBUG
        terminal|=process==Process::Desktop;
#endif
#ifdef __ANDROID__
        s.terminal=std::make_unique<spdlog::logger>("casioemu",std::make_shared<spdlog::sinks::android_sink_mt>("CasioEmu"));
#else
        if(terminal)s.terminal=std::make_unique<spdlog::logger>("casioemu",std::make_shared<spdlog::sinks::stderr_sink_mt>());
#endif
        if(s.terminal)configure(*s.terminal);
#endif
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
        bool own=process!=Process::Worker;
        if(own) {
            auto directory=createHostDirectory(workingDirectory);
            s.root=std::move(directory.root);
            s.directory=std::move(directory.directory);
            s.active=std::move(directory.active);
        } else {
            auto id=args.find("log_instance");
            auto name=id!=args.end()&&digits(id->second)?id->second:"unknown";
            s.instance=name;
            auto found=args.find("log_session");
            if(found==args.end()||found->second.empty())throw std::runtime_error("no parent log session");
            fs::path dir;
#ifdef _WIN32
            // SDL2main supplies UTF-8 argv, but the pure server's CRT main
            // can use the active ANSI codepage. LaunchCore passed this new
            // internal path as UTF-16; preserve it without changing the
            // interpretation of the other existing command-line options.
            int count=0;
            if(auto wide=CommandLineToArgvW(GetCommandLineW(),&count)) {
                struct FreeArgs { LPWSTR* value; ~FreeArgs(){LocalFree(value);} } release{wide};
                constexpr std::wstring_view prefix=L"log_session=";
                for(int i=1;i<count;++i) {
                    std::wstring_view value(wide[i]);
                    if(value.starts_with(prefix)){dir=std::wstring(value.substr(prefix.size()));break;}
                }
            }
#endif
            if(dir.empty())dir=fs::path(std::u8string(found->second.begin(),found->second.end()));
            if(!dir.is_absolute()||!sessionName(filename(dir))||filename(dir.parent_path())!="logs"||
                !realDirectory(dir)||!realDirectory(dir.parent_path()))throw std::runtime_error("invalid parent log session");
            s.root=dir.parent_path();
            Lease coordinate(s.root/".sessions",false);
            if(!coordinate.lock(true,500ms))throw std::runtime_error("log coordination unavailable");
            auto active=std::make_unique<Lease>(dir/".active",false);
            if(!active->lock(false,500ms)||!absent(dir/".completed"))
                throw std::runtime_error("parent log lease unavailable");
            s.directory=std::move(dir);
            s.active=std::move(active);
        }
        bool wantFile=process!=Process::Headless || (args.contains("log_file")&&args.at("log_file")=="1");
        if(wantFile) {
            auto stem=own?std::string("host"):"worker-"+s.instance+"-"+std::to_string(processId());
            std::unique_ptr<NativeWriter> initial;
            if(!own) {
                Lease coordinate(s.directory/".workers",true);
                if(!coordinate.lock(true,500ms))throw std::runtime_error("worker log coordination unavailable");
                const auto base=stem;
                // PID reuse or any occupied current/history filename must
                // never merge two groups. Reserve the current atomically.
                for(unsigned n=0;n<1000;++n) {
                    stem=n?base+"-"+std::to_string(n):base;
                    if(!freeWriterStem(s.directory,stem))continue;
                    auto candidate=std::make_unique<NativeWriter>(logPath(s.directory,stem));
                    if(!candidate->valid())continue;
                    initial=std::move(candidate);break;
                }
                if(!initial)throw std::runtime_error("worker diagnostic filename unavailable");
                auto active=std::make_unique<Lease>(s.directory/(stem+".active"),true);
                if(!active->lock(false))throw std::runtime_error("worker log lease unavailable");
                s.workerStem=stem;s.workerActive=std::move(active);
                cleanupWorkersLocked(s.directory);
            } else {
                if(!freeWriterStem(s.directory,stem))throw std::runtime_error("unexpected host diagnostic filename");
                initial=std::make_unique<NativeWriter>(logPath(s.directory,stem));
                if(!initial->valid())throw std::runtime_error("host diagnostic filename unavailable");
            }
            s.writer=std::make_unique<Lease>(s.directory/(stem+".lck"),true);
            if(!s.writer->lock(true,500ms))throw std::runtime_error("log writer unavailable");
            Unlock unlock{*s.writer};
            s.fileSink=std::make_shared<SecureRotatingSink>(s.directory,stem,std::move(initial));
            s.file=std::make_unique<spdlog::logger>("casioemu",s.fileSink);
            configure(*s.file);
        }
#endif
    } catch(...) {
        // Keep any terminal sink and already established parent lease. Failed
        // directory setup never prevents a real host/worker from starting.
        try {
            std::lock_guard guard(s.mutex);
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
            s.file.reset();s.fileSink.reset();
            if(!s.active) s.directory.clear();
#endif
        } catch(...) {}
        std::fputs("[CasioEmu] File diagnostics unavailable; continuing.\n",stderr);
    }
    Info("Lifecycle","%s started; version %s; PID %lu",process==Process::Desktop?"Desktop":
        process==Process::Worker?"Worker":"Headless",GIT_COMMIT_HASH,
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
        processId()
#else
        0ul
#endif
    );
}
Session::~Session(){
    Info("Lifecycle","Process shutting down");
    auto& s=state();
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    fs::path root;
#endif
    try {
        std::lock_guard guard(s.mutex);
#if !defined(__EMSCRIPTEN__)
        s.file.reset();
        s.terminal.reset();
#endif
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
        s.fileSink.reset();s.writer.reset();
        if(s.workerActive){
            completedAt(s.directory/(s.workerStem+".completed"));
            s.workerActive.reset();
            cleanupWorkers(s.directory);
        }
        s.active.reset();
        root=std::move(s.root);
        s.directory.clear();
#endif
        s.started=false;
    } catch(...) {}
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    cleanup(root);
#endif
}

fs::path SessionDirectory() {
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    auto& s=state();std::lock_guard guard(s.mutex);return s.directory;
#else
    return {};
#endif
}

void WorkerExited(const fs::path& directory,const std::string& instance,unsigned long pid) noexcept {
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    try {
        if(directory.empty()||!realDirectory(directory)||!digits(instance))return;
        Lease sessions(directory.parent_path()/".sessions",false);
        if(!sessions.lock(true,200ms))return;
        Lease workers(directory/".workers",false);
        if(!workers.lock(true,200ms))return;
        const auto base="worker-"+instance+"-"+std::to_string(pid);
        std::error_code ec;
        for(fs::directory_iterator it(directory,ec),end;!ec&&it!=end;it.increment(ec)) {
            auto name=filename(it->path());
            if(!name.ends_with(".active"))continue;
            name.resize(name.size()-7);
            if(name!=base&&!(name.starts_with(base+"-")&&writerName(name)))continue;
            Lease active(it->path(),false);
            if(active.lock(true))completedAt(directory/(name+".completed"));
        }
        cleanupWorkersLocked(directory);
    }catch(...){}
#else
    (void)directory;(void)instance;(void)pid;
#endif
}

#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
namespace {
bool record(std::string_view line) {
    return line.size()>36 && line[4]=='-' && line[7]=='-' && line[10]==' ' &&
        line.find(" [casioemu] [")!=line.npos;
}
// Read only the size captured at open, ignoring a raced/partial final record.
// Windows handles permit renames while an old rotation is still being read.
void copyRecords(NativeWriter& out,const SafeReader& file,size_t& budget,bool& truncated) {
    if(!file.valid||!file.size)return;
    if(!budget){truncated=true;return;}
    auto start=file.size>budget?file.size-budget:0;
    bool skip=start!=0;
    if(skip)truncated=true;
    std::string line;
    char block[16384];
    for(uint64_t offset=start;offset<file.size;) {
        auto bytes=file.read(offset,block,static_cast<size_t>((std::min)(uint64_t(sizeof(block)),file.size-offset)));
        if(!bytes){truncated=true;break;}
        offset+=bytes;
        for(size_t i=0;i<bytes;++i) {
            if(block[i]=='\n') {
                if(!skip && record(line)) {
                    if(line.size()+1>budget){truncated=true;return;}
                    out.write(line.data(),line.size());out.put('\n');budget-=line.size()+1;
                } else if(!skip)truncated=true;
                line.clear();skip=false;
            } else if(!skip) {
                if(line.size()<4096)line.push_back(block[i]);
                else {line.clear();skip=true;truncated=true;}
            }
        }
    }
    if(!line.empty())truncated=true;
}
void copySession(NativeWriter& out,const fs::path& dir,size_t& budget,bool& truncated) {
    std::set<std::string> stems;
    std::error_code ec;
    for(fs::directory_iterator it(dir,ec),end;!ec&&it!=end;it.increment(ec)) {
        auto name=filename(it->path());
        if(name.ends_with(".lck") && writerName(std::string_view(name).substr(0,name.size()-4)))
            stems.insert(name.substr(0,name.size()-4));
    }
    if(ec)truncated=true;
    for(const auto& stem:stems) {
        std::vector<std::pair<std::string,std::unique_ptr<SafeReader>>> files;
        {
            // Briefly coordinate worker-group deletion while opening handles,
            // not while copying the potentially slow file contents.
            std::unique_ptr<Lease> group,active;
            if(stem!="host") {
                group=std::make_unique<Lease>(dir/".workers",false);
                if(!group->lock(false,250ms)){truncated=true;continue;}
                active=std::make_unique<Lease>(dir/(stem+".active"),false);
                if(!active->lock(false)){truncated=true;continue;}
            }
            Lease lease(dir/(stem+".lck"),false);
            if(!lease.lock(false,250ms)){truncated=true;continue;}
            for(size_t i=0;i<=historyFiles;++i) {
                auto name=stem+(i?"."+std::to_string(i):"")+".log";
                auto file=std::make_unique<SafeReader>(dir/name);
                if(file->valid && file->size)files.emplace_back(name,std::move(file));
            }
        }
        for(const auto& [name,file]:files) {
            std::string heading="\n--- "+filename(dir)+" / "+name+" ---\n";
            if(budget<heading.size()+1){truncated=true;return;}
            out<<heading;budget-=heading.size();
            copyRecords(out,*file,budget,truncated);
        }
    }
}
}
#endif

Export ExportLogs() {
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
    throw std::runtime_error("diagnostics-unavailable");
#else
    auto& s=state();
    std::lock_guard exportGuard(s.exportMutex);
    auto current=SessionDirectory();
    if(current.empty() || !realDirectory(current))throw std::runtime_error("diagnostics-unavailable");
    auto snapshot=s.snapshot.lock();
    if(!snapshot) {
        // Parallel downloads share the same immutable snapshot, each with its
        // own read cursor. It disappears once the last transfer finishes.
        snapshot=std::make_shared<SnapshotFile>();
        for(unsigned i=0;i<100;++i) {
            auto dir=current/(".export-"+std::to_string(processId())+"-"+std::to_string(i));
            if(createPrivateDirectory(dir)){snapshot->directory=std::move(dir);break;}
        }
        if(snapshot->directory.empty())throw std::runtime_error("diagnostics-unavailable");
        snapshot->path=snapshot->directory/"diagnostics.txt";
        NativeWriter out(snapshot->path);
        if(!out.valid())throw std::runtime_error("diagnostics-unavailable");
        snapshot->identity=out.identity;
        out<<"CasioEmuMsvc diagnostics\nVersion: "<<GIT_COMMIT_HASH<<
            "\nScope: current host and up to three most recent completed sessions.\n";
        size_t budget=exportBytes-1024;
        bool truncated=false;
        copySession(out,current,budget,truncated);
        std::vector<std::pair<fs::path,std::unique_ptr<Lease>>> completed;
        {
            Lease coordinate(current.parent_path()/".sessions",false);
            if(coordinate.lock(true,500ms)){
                // Hold completed-session leases while capturing. Other active
                // hosts (including workers whose host exited) are skipped.
                for(const auto& dir:completedSessionsLocked(current.parent_path())) {
                    if(dir==current)continue;
                    auto active=std::make_unique<Lease>(dir/".active",false);
                    if(!active->lock(true))continue;
                    completed.emplace_back(dir,std::move(active));
                    if(completed.size()==completedSessions)break;
                }
            } else truncated=true;
        }
        for(const auto& [dir,lease]:completed)copySession(out,dir,budget,truncated);
        if(truncated)out<<"\n[Some diagnostic records were omitted: snapshot size, busy writer, or incomplete record.]\n";
        if(budget==exportBytes-1024)out<<"\nNo stored application log records. The headless host may be using terminal-only logging.\n";
        snapshot->size=out.size;out.finish();
        s.snapshot=snapshot;
    }
    auto stream=std::make_shared<SnapshotInput>(snapshot);
    if(!*stream)throw std::runtime_error("diagnostics-unavailable");
    return {std::move(stream),snapshot->size};
#endif
}

bool OpenLogDirectory() noexcept {
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
    return false;
#else
    try {
        auto dir=SessionDirectory();
        if(dir.empty()||!realDirectory(dir))return false;
        dir=dir.parent_path();
        if(!realDirectory(dir))return false;
#ifdef _WIN32
        struct Apartment {
            HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            ~Apartment(){if(SUCCEEDED(hr))CoUninitialize();}
        } apartment;
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",dir.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
#else
#ifdef __APPLE__
        std::string command="/usr/bin/open";
#else
        std::string command="xdg-open";
#endif
        auto path=dir.string();char* argv[]={command.data(),path.data(),nullptr};pid_t pid;
        if(posix_spawnp(&pid,command.c_str(),nullptr,nullptr,argv,environ))return false;
        // Detect quick failures (e.g. xdg-open has no file manager) without
        // waiting indefinitely for an application which stays running.
        const auto deadline=std::chrono::steady_clock::now()+200ms;
        do {
            int status=0;
            const auto ended=waitpid(pid,&status,WNOHANG);
            if(ended==pid)return WIFEXITED(status)&&WEXITSTATUS(status)==0;
            if(ended<0&&errno!=EINTR)return false;
            std::this_thread::sleep_for(10ms);
        }while(std::chrono::steady_clock::now()<deadline);
        std::thread([pid]{while(waitpid(pid,nullptr,0)<0&&errno==EINTR){}}).detach();
        return true;
#endif
    } catch(...) {return false;}
#endif
}

void AttachHeadlessConsole() noexcept {
#ifdef _WIN32
    // A console-subsystem process already has correctly inherited CRT
    // handles, including any command-shell redirection.
    if(GetConsoleCP() && _fileno(stdout)>=0 && _fileno(stderr)>=0) {
        SetConsoleCP(CP_UTF8);SetConsoleOutputCP(CP_UTF8);
        SetConsoleCtrlHandler(nullptr,FALSE);
        return;
    }
    // Save inherited pipes/files (including NUL) before AttachConsole can
    // replace the process's standard handles.
    auto duplicate=[](HANDLE source)->HANDLE {
        HANDLE copy=nullptr;
        if(source && source!=INVALID_HANDLE_VALUE &&
            DuplicateHandle(GetCurrentProcess(),source,GetCurrentProcess(),&copy,0,FALSE,DUPLICATE_SAME_ACCESS))return copy;
        return nullptr;
    };
    DWORD ids[]={STD_INPUT_HANDLE,STD_OUTPUT_HANDLE,STD_ERROR_HANDLE};
    HANDLE saved[3]{};
    for(int i=0;i<3;++i) {
        auto source=GetStdHandle(ids[i]);DWORD mode=0;
        if(source&&source!=INVALID_HANDLE_VALUE&&!GetConsoleMode(source,&mode))saved[i]=duplicate(source);
    }
    const bool console=AttachConsole(ATTACH_PARENT_PROCESS)||GetLastError()==ERROR_ACCESS_DENIED;
    if(console){SetConsoleCP(CP_UTF8);SetConsoleOutputCP(CP_UTF8);SetConsoleCtrlHandler(nullptr,FALSE);}
    FILE* streams[]={stdin,stdout,stderr};
    for(int i=0;i<3;++i) {
        auto source=saved[i]?saved[i]:duplicate(GetStdHandle(ids[i]));
        if(!source)continue;
        int fd=_open_osfhandle(reinterpret_cast<intptr_t>(source),i==0?_O_RDONLY|_O_TEXT:_O_WRONLY|_O_TEXT);
        if(fd<0){CloseHandle(source);continue;}
        auto target=_fileno(streams[i]);
        if(target<0) {
            if(std::freopen("NUL",i==0?"r":"w",streams[i]))target=_fileno(streams[i]);
        }
        if(target>=0 && (fd==target || _dup2(fd,target)==0)) {
            SetStdHandle(ids[i],reinterpret_cast<HANDLE>(_get_osfhandle(target)));
        }
        if(fd!=target)_close(fd);
    }
#endif
}
}
