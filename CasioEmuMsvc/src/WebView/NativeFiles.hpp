#pragma once
// The native picker gives the host a capability, never a path/URI from JS.
// File I/O is done on a backend worker, not the WebView event/UI thread.
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <cstdint>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <algorithm>

namespace casioemu::desktop {
struct FileTooLarge : std::runtime_error { FileTooLarge():std::runtime_error("File too large"){} };
struct FileCancelled : std::runtime_error { FileCancelled():std::runtime_error("File cancelled"){} };
inline void requireFileActive(const std::atomic<bool>& cancelled) {
    if(cancelled.load())throw FileCancelled();
}
enum class PickerMode { Package, Save, ModelFolder, Text, RestoreText };
struct NativeFile {
    std::filesystem::path directory; // Only set by a native folder selection.
    std::string name; // display basename, never a path
    std::function<std::string(size_t,const std::atomic<bool>&)> read;
    std::function<void(std::string_view,const std::atomic<bool>&)> write;
    std::function<bool(bool)> remember; // Persist only a user-selected text source.
    std::function<void()> cancel,release;
    ~NativeFile(){try{if(release)release();}catch(...){}}
};
struct NativeFileChoice {
    std::shared_ptr<NativeFile> file;
    bool failed=false;
};
using NativeFileChosen=std::function<void(NativeFileChoice)>;
using NativeFilePicker=std::function<void(PickerMode,std::string,NativeFileChosen)>;

inline std::string pathBasename(const std::filesystem::path& path) {
    auto name=path.filename().u8string();
    return {name.begin(),name.end()};
}

inline std::shared_ptr<NativeFile> nativePathFile(std::filesystem::path path,bool save) {
    namespace fs=std::filesystem;
    auto file=std::make_shared<NativeFile>();
    file->name=pathBasename(path);
    if(!save) {
        file->read=[path=std::move(path)](size_t limit,const std::atomic<bool>& cancelled) {
            requireFileActive(cancelled);
            // Only the path selected by the OS picker reaches this lambda.
            if(fs::is_symlink(path)||!fs::is_regular_file(path))throw std::runtime_error("Cannot open file");
            const auto n=fs::file_size(path);
            if(n>limit)throw FileTooLarge();
            std::ifstream in(path,std::ios::binary);
            if(!in)throw std::runtime_error("Cannot open file");
            std::string out;
            out.reserve(static_cast<size_t>(n));
            std::array<char,64*1024> block;
            for(;;){
                requireFileActive(cancelled);
                auto want=(std::min)(block.size(),limit-out.size()+1);
                in.read(block.data(),static_cast<std::streamsize>(want));
                auto got=static_cast<size_t>(in.gcount());
                if(got>limit-out.size())throw FileTooLarge();
                out.append(block.data(),got);
                if(in.bad()||(in.fail()&&!in.eof()))throw std::runtime_error("Cannot read file");
                if(in.eof()||!got)break;
            }
            requireFileActive(cancelled);
            return out;
        };
    }else {
        file->write=[path=std::move(path)](std::string_view data,const std::atomic<bool>& cancelled) {
            requireFileActive(cancelled);
            // Keep an existing user-approved destination intact if generation,
            // disk writes or cancellation fail. The staging directory is
            // exclusive and on the same filesystem as the selected file.
            std::random_device random;
            fs::path stage;
            for(unsigned i=0;i<8;++i){
                auto candidate=path.parent_path()/(".casioemu-save-"+std::to_string(random())+"-"+std::to_string(random()));
                if(fs::create_directory(candidate)){stage=std::move(candidate);break;}
            }
            if(stage.empty())throw std::runtime_error("Cannot stage file");
            struct Cleanup{fs::path path;~Cleanup(){std::error_code e;fs::remove_all(path,e);}} cleanup{stage};
            const auto temporary=stage/"output";
            std::ofstream out(temporary,std::ios::binary);
            if(!out)throw std::runtime_error("Cannot open file");
            for(size_t offset=0;offset<data.size();){
                requireFileActive(cancelled);
                const auto amount=(std::min)(size_t(64*1024),data.size()-offset);
                out.write(data.data()+offset,static_cast<std::streamsize>(amount));
                if(!out)throw std::runtime_error("Cannot write file");
                offset+=amount;
            }
            out.close();
            if(!out)throw std::runtime_error("Cannot write file");
            requireFileActive(cancelled);
            fs::rename(temporary,path);
        };
    }
    return file;
}

#ifndef __ANDROID__
// Keep paths out of the web document and outside the model/import directory.
inline std::filesystem::path textPreference() {
    namespace fs=std::filesystem;
#ifdef _WIN32
    if(auto root=_wgetenv(L"LOCALAPPDATA");root && *root)
        return fs::path(root)/"CasioEmu"/"custom-text.path";
#else
#ifndef __APPLE__
    if(auto root=std::getenv("XDG_CONFIG_HOME");root && fs::path(root).is_absolute())
        return fs::path(root)/"CasioEmu"/"custom-text.path";
#endif
    if(auto home=std::getenv("HOME");home && *home){
#ifdef __APPLE__
        return fs::path(home)/"Library"/"Application Support"/"CasioEmu"/"custom-text.path";
#else
        return fs::path(home)/".config"/"CasioEmu"/"custom-text.path";
#endif
    }
#endif
    throw std::runtime_error("No user configuration directory");
}

inline std::string savedTextPath() {
    const auto config=textPreference();
    if(!std::filesystem::exists(config))return {};
    return nativePathFile(config,false)->read(128*1024,std::atomic<bool>{false});
}

inline std::shared_ptr<NativeFile> desktopTextFile(const std::filesystem::path& path) {
    auto file=nativePathFile(path,false);
    file->remember=[path](bool enabled){
        static std::mutex mutex;
        std::lock_guard lock(mutex);
        try {
            const auto config=textPreference();
            auto utf8=path.u8string();
            std::string value(utf8.begin(),utf8.end());
            if(!enabled){
                // An older debugger must not forget a newer selection.
                if(savedTextPath()==value)std::filesystem::remove(config);
            }else{
                if(!path.is_absolute() || value.size()>128*1024)return false;
                std::filesystem::create_directories(config.parent_path());
                nativePathFile(config,true)->write(value,std::atomic<bool>{false});
            }
            return true;
        }catch(...){return false;}
    };
    return file;
}

inline NativeFileChoice restoreDesktopText() {
    try{
        const auto value=savedTextPath();
        if(value.empty())return {};
        auto path=std::filesystem::u8path(value);
        if(!path.is_absolute() || value.find('\0')!=value.npos)return {{},true};
        return {desktopTextFile(path)};
    }catch(...){return {{},true};}
}
#endif

inline std::shared_ptr<NativeFile> selectedPath(const std::filesystem::path& path,PickerMode mode) {
#ifndef __ANDROID__
    if(mode==PickerMode::Text)return desktopTextFile(path);
#endif
    if(mode!=PickerMode::ModelFolder)return nativePathFile(path,mode==PickerMode::Save);
    auto file=std::make_shared<NativeFile>();
    file->directory=path;
    return file;
}

// Same cheap header hint as the browser SDK; the shared, bounded importer
// remains the only authority on archive validity/passwords.
inline bool packagePasswordHint(std::string_view bytes) {
    size_t at=0;
    auto vector=[&](size_t expected=0,bool nonempty=false){
        if(bytes.size()-at<8)return false;
        uint64_t n=0;
        for(unsigned i=0;i<8;++i)n|=uint64_t(static_cast<unsigned char>(bytes[at+i]))<<(8*i);
        at+=8;
        if(n>bytes.size()-at||(expected&&n!=expected)||(nonempty&&!n))return false;
        at+=static_cast<size_t>(n);
        return true;
    };
    if(!vector(0,true)||!vector()||!vector(0,true)||at==bytes.size())return false;
    auto mode=static_cast<unsigned char>(bytes[at++]);
    if(mode!=1&&mode!=2)return false;
    if(mode==2&&(!vector(16)||!vector(12)||!vector(32)))return false;
    return bytes.size()-at>4;
}

inline std::string packageStem(std::string_view name) {
    if(name.size()>=8){
        auto suffix=name.substr(name.size()-8);
        std::string lower(suffix);
        for(char& c:lower)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
        if(lower==".package")name.remove_suffix(8);
    }
    // Match the existing JS File.name sanitization, including the two
    // UTF-16 surrogate code units for a supplementary character.
    std::string stem;
    for(size_t i=0;i<name.size()&&stem.size()<80;){
        auto c=static_cast<unsigned char>(name[i++]);
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_')stem+=char(c);
        else {
            stem+='_';
            if(c>=0xf0&&c<0xf8&&stem.size()<80)stem+='_';
            if(c>=0xc0)while(i<name.size()&&(static_cast<unsigned char>(name[i])&0xc0)==0x80)++i;
        }
    }
    return stem.empty()?"model":stem;
}

inline std::string suggestedFileName(std::string name) {
    for(char& c:name)if(static_cast<unsigned char>(c)<32||std::string_view("<>:\"/\\|?*").find(c)!=std::string_view::npos)c='_';
    if(name.empty()||name=="."||name=="..")return "model.package";
    return name;
}
}
