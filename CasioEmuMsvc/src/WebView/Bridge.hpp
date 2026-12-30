#pragma once
#include "../Server/AppRuntime.hpp"
#include "NativeFiles.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace casioemu::desktop {
// The host uses JSON but does not need the model/wire definitions. Keeping
// Protocol.hpp out of this header avoids leaking the legacy global Rect into
// platform SDKs (notably AppKit's MacTypes.h).
using Json=nlohmann::json;
using Task=std::function<void()>;

class Backend {
    std::string executable;
    server::AppRuntime runtime;
    void enqueueControl(Task job);
    std::mutex jobsMutex;
    std::condition_variable available;
    std::deque<Task> jobs;
    std::vector<std::thread> workers;
    bool closed=false;
public:
    Backend(const std::map<std::string,std::string>& args,const char* executable);
    ~Backend();
    bool enqueue(Task job);
    server::Selection selected();
    net::Response request(net::Request req);
    net::Response resource(net::Request req);
    net::Session connect(std::string id,net::Wake wake);
    void stop(std::string id);
    void cancelAuthorization();
    bool canOpenVerification(std::string_view url);
    bool modelTransferEnabled() const {return runtime.modelTransferEnabled();}
#ifdef __ANDROID__
    std::string shortcutModel(const std::filesystem::path& folder);
    void setForeground(bool active);
    void completeAndroidAuthorization(std::string grant);
#endif
};

// One bridge belongs to one top-level document. Platform callbacks construct
// it only for trusted app pages; external pages never get access to this type.
class Bridge : public std::enable_shared_from_this<Bridge> {
public:
    using Schedule=std::function<void(Task)>;
    using Send=std::function<void(std::string)>;
    using External=std::function<bool(const std::string&)>;
    // The host owns the mapping. The client gets a read-only view and
    // acknowledges each packet before this slot can be reused.
    using Share=std::function<std::shared_ptr<unsigned char>(unsigned,size_t)>;
    using Resource=std::function<void(net::Response)>;
private:
    Backend& backend;
    Schedule schedule;
    Send send;
    External openExternal;
    Share share;
    NativeFilePicker picker;
    std::shared_ptr<unsigned char> shared;
    bool mapped=false;
    bool binary=false;
    net::Packet pendingPacket; // Retain until credit so a failed read can retry as Base64.
    static constexpr size_t block=48*1024;
    // Android's Java/JS bridge incurs repeated UI thread round trips. The
    // larger upload still fits the existing Base64/JSON envelope limits.
    static constexpr size_t mobileUploadBlock=192*1024;
    static constexpr size_t maxInflight=8;
    struct Upload {
        net::Request request;
        size_t length;
        size_t blockSize;
    };
    struct Download {
        std::string data;
        size_t offset=0;
    };
    std::map<unsigned,Upload> uploads;
    std::map<unsigned,Download> downloads;
    std::set<unsigned> pending;
    struct FileJob {
        enum class Kind {Pick,Import,Export,Read};
        Kind kind;
        std::atomic<bool> cancelled{false},started{false};
        std::shared_ptr<NativeFile> file;
        std::string token;
        explicit FileJob(Kind kind):kind(kind){}
        void cancel(){cancelled=true;try{if(file&&file->cancel)file->cancel();}catch(...){}}
    };
    struct SelectedPackage {
        std::string name;
        std::shared_ptr<const std::string> bytes;
        std::shared_ptr<FileJob> importing;
    };
    std::map<std::string,SelectedPackage> packages;
    std::map<unsigned,std::shared_ptr<FileJob>> fileJobs;
    net::Session session;
    unsigned channel=0;
    bool credit=false;
    bool closed=false;
    std::atomic<bool> queued=false;

    void emit(const Json& payload);
    void response(unsigned id,net::Response value);
    void submit(unsigned id,net::Request req);
    void pump();
    void schedulePump();
    void detach(bool notify);
    void request(unsigned id,const Json& msg);
    std::shared_ptr<NativeFile> textSource;
    std::string textToken;
    std::shared_ptr<const std::string> lastText;
    void pickLocal(unsigned id,PickerMode mode);
    void readLocal(unsigned id,const std::shared_ptr<FileJob>& job,bool folder,bool force);
    void pickPackage(unsigned id);
    void importSelectedPackage(unsigned id,const Json& msg);
    void exportSelectedFile(unsigned id,const Json& msg);
    void chooseFile(unsigned id,PickerMode mode,std::string name,NativeFileChosen completion);
    bool currentFileJob(unsigned id,const std::shared_ptr<FileJob>& job) const;
    void finishFile(unsigned id,const std::shared_ptr<FileJob>& job,net::Response result);
    void cancelFile(unsigned id);

public:
    Bridge(Backend& native,Schedule schedule,Send send,External open,Share share={},NativeFilePicker picker={})
        : backend(native),schedule(std::move(schedule)),send(std::move(send)),openExternal(std::move(open)),share(std::move(share)),picker(std::move(picker)) {}
    ~Bridge();
    net::Packet binaryPacket(unsigned id) const { return id==channel ? pendingPacket : nullptr; }
    void message(std::string_view json);
    void pasteReply(unsigned id,const char* text) {
        emit({{"type","paste-text"},{"id",id},{"payload",text ? Json(text) : Json(nullptr)}});
    }
    void resource(std::string uri,Resource receive);
    void close();
};

std::string responseBytes(net::Response&);
}
