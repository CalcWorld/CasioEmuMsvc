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
#include <utility>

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
#endif
#include <spdlog/sinks/base_sink.h>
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

#if !defined(__EMSCRIPTEN__)
#include "Diagnostics/Sessions.inc"
#include "Diagnostics/Files.inc"
#include "Diagnostics/Snapshot.inc"
#endif

struct State {
    std::mutex mutex;
    std::string instance="host";
    bool started=false;
#if !defined(__EMSCRIPTEN__)
    std::unique_ptr<spdlog::logger> terminal,file;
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
        if(s.file && s.fileSink && s.fileSink->available() && s.writer && s.writer->lock(true,100ms)) {
            Unlock unlock{*s.writer};emit(*s.file);sent|=s.fileSink->available();
        }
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
#if !defined(__EMSCRIPTEN__)
        bool own=process!=Process::Worker;
        if(own) {
            s.instance="host";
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
#if !defined(__EMSCRIPTEN__)
            s.file.reset();s.fileSink.reset();
            if(!s.active) s.directory.clear();
#endif
        } catch(...) {}
        std::fputs("[CasioEmu] File diagnostics unavailable; continuing.\n",stderr);
    }
    Info("Lifecycle","%s started; version %s; PID %lu",process==Process::Desktop?"Desktop":
        process==Process::Worker?"Worker":"Headless",GIT_COMMIT_HASH,
#if !defined(__EMSCRIPTEN__)
        processId()
#else
        0ul
#endif
    );
}
Session::~Session(){
    Info("Lifecycle","Process shutting down");
    auto& s=state();
#if !defined(__EMSCRIPTEN__)
    fs::path root;
#endif
    try {
        std::lock_guard guard(s.mutex);
#if !defined(__EMSCRIPTEN__)
        s.file.reset();
        s.terminal.reset();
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
#if !defined(__EMSCRIPTEN__)
    cleanup(root);
#endif
}

fs::path SessionDirectory() {
#if !defined(__EMSCRIPTEN__)
    auto& s=state();std::lock_guard guard(s.mutex);return s.directory;
#else
    return {};
#endif
}

void WorkerExited(const fs::path& directory,const std::string& instance,unsigned long pid) noexcept {
#if !defined(__EMSCRIPTEN__)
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

Export ExportLogs() {
#if defined(__EMSCRIPTEN__)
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
