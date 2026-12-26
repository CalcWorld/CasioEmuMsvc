// Private to Diagnostics.cpp, inside the logger anonymous namespace.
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
