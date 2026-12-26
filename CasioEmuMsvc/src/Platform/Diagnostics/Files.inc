// Private to Diagnostics.cpp, inside the logger anonymous namespace.
struct FileIdentity {
#ifdef _WIN32
    DWORD volume=0;
    uint64_t index=0;
#else
    decltype(std::declval<struct stat>().st_dev) device=0;
    decltype(std::declval<struct stat>().st_ino) inode=0;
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
