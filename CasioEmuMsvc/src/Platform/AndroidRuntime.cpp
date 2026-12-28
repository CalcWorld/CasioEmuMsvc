// Android-specific host + bound worker launcher. All emulator operations and
// MessagePack framing remain in the common runtime. No UI HTTP/WS listener.
#include "AndroidPlatform.hpp"
#include "Diagnostics.hpp"
#include "../Server/CoreProcess.hpp"
#include "../Server/Worker.hpp"
#include "../WebView/Bridge.hpp"
#include <csignal>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>

namespace casioemu::android {
namespace {
JavaVM* vm=nullptr;
jclass gameClass=nullptr;
std::filesystem::path pluginRoot;
struct Attachment {
    JNIEnv* env=nullptr;
    bool attached=false;
    Attachment() {
        if (!vm) return;
        auto result=vm->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6);
        if (result==JNI_EDETACHED) {
            if (vm->AttachCurrentThread(&env,nullptr)==JNI_OK) attached=true;
            else env=nullptr;
        } else if (result!=JNI_OK) env=nullptr;
    }
    ~Attachment() {if(attached) vm->DetachCurrentThread();}
};
bool exception(JNIEnv* env) {
    if (!env || !env->ExceptionCheck()) return false;
    env->ExceptionClear();return true;
}
std::string read(JNIEnv* env,jbyteArray input) {
    if(!input)return {};
    std::string value(env->GetArrayLength(input),'\0');
    if(!value.empty())env->GetByteArrayRegion(input,0,static_cast<jsize>(value.size()),reinterpret_cast<jbyte*>(value.data()));
    return value;
}
jbyteArray bytes(JNIEnv* env,std::string_view value) {
    if(value.size()>INT32_MAX)return nullptr;
    auto result=env->NewByteArray(static_cast<jsize>(value.size()));
    if(result&&!value.empty())env->SetByteArrayRegion(result,0,static_cast<jsize>(value.size()),reinterpret_cast<const jbyte*>(value.data()));
    return result;
}
jmethodID method(JNIEnv* env,const char* name,const char* signature) {
    auto result=env->GetStaticMethodID(gameClass,name,signature);
    if(exception(env))return nullptr;
    return result;
}
void deliver(long long document,std::string_view message) {
    auto env=Env();if(!env)return;
    auto fn=method(env,"deliverNative","(J[B)V");if(!fn)return;
    auto data=bytes(env,message);
    env->CallStaticVoidMethod(gameClass,fn,jlong(document),data);
    if(data)env->DeleteLocalRef(data);exception(env);
}
void deliverPacket(long long document,unsigned id,unsigned nonce,const net::Packet& packet) {
    auto env=Env();if(!env)return;
    auto fn=method(env,"deliverNativePacket","(JII[B)V");if(!fn)return;
    // Build the WebView envelope directly in the Java array, off the UI thread.
    jbyteArray data=nullptr;
    if(packet && packet->size()<=INT32_MAX-8) {
        data=env->NewByteArray(static_cast<jsize>(packet->size()+8));
        if(!data) {exception(env);return;}
        jbyte header[8];
        for(unsigned i=0;i<4;++i) {
            header[i]=static_cast<jbyte>(id>>(8*i));
            header[i+4]=static_cast<jbyte>(nonce>>(8*i));
        }
        env->SetByteArrayRegion(data,0,8,header);
        if(!packet->empty())env->SetByteArrayRegion(data,8,static_cast<jsize>(packet->size()),
            reinterpret_cast<const jbyte*>(packet->data()));
    }
    env->CallStaticVoidMethod(gameClass,fn,jlong(document),jint(id),jint(nonce),data);
    if(data)env->DeleteLocalRef(data);exception(env);
}
bool external(const std::string& url) {
    auto env=Env();if(!env)return false;
    auto fn=method(env,"openExternalFromNative","([B)Z");if(!fn)return false;
    auto value=bytes(env,url);
    auto ok=env->CallStaticBooleanMethod(gameClass,fn,value)==JNI_TRUE;
    if(value)env->DeleteLocalRef(value);
    return !exception(env)&&ok;
}

// Java owns the original provider descriptor. Hold its object for the
// duration of this background call and borrow the raw fd; never detach the
// original ParcelFileDescriptor or lose reliable provider close errors.
void releaseNativeFile(uint64_t token) {
    if(!token)return;
    auto env=Env();if(!env)return;
    auto fn=method(env,"releaseNativeFile","(J)V");
    if(fn)env->CallStaticVoidMethod(gameClass,fn,jlong(token));
    exception(env);
}
class BorrowedDocument {
    JNIEnv* env=Env();
    jobject document=nullptr;
    jmethodID finishMethod=nullptr;
public:
    int fd=-1;
    int64_t offset=0,length=-1;
    BorrowedDocument(uint64_t token,bool save) {
        auto fn=env?method(env,"openNativeFile","(JZ)Lcom/tele/u8emulator/Game$NativeDocument;"):nullptr;
        if(!fn)throw std::runtime_error("Selected file unavailable");
        document=env->CallStaticObjectMethod(gameClass,fn,jlong(token),jboolean(save));
        if(exception(env)||!document)throw std::runtime_error("Selected file unavailable");
        auto cls=env->GetObjectClass(document);
        if(cls) {
            finishMethod=env->GetMethodID(cls,"finish","(Z)Z");
            if(!exception(env)){
                auto fdField=env->GetFieldID(cls,"fd","I");
                auto offField=env->GetFieldID(cls,"offset","J");
                auto lenField=env->GetFieldID(cls,"length","J");
                if(!exception(env)&&fdField&&offField&&lenField){
                    fd=env->GetIntField(document,fdField);
                    offset=env->GetLongField(document,offField);
                    length=env->GetLongField(document,lenField);
                }
            }
            env->DeleteLocalRef(cls);
        }
        if(exception(env)||fd<0||offset<0||length<-1||!finishMethod){
            close(false);throw std::runtime_error("Invalid selected file descriptor");
        }
    }
    BorrowedDocument(const BorrowedDocument&)=delete;
    ~BorrowedDocument(){close(false);}
    bool close(bool success) noexcept {
        if(!document)return true;
        bool ok=finishMethod&&env->CallBooleanMethod(document,finishMethod,jboolean(success))==JNI_TRUE;
        if(exception(env))ok=false;
        env->DeleteLocalRef(document);document=nullptr;return ok;
    }
};
void configureDocumentStream(const BorrowedDocument& document) {
    // The selected provider may return a pipe/socket instead of a seekable
    // regular file. A regular AFD range starts at an absolute offset,
    // including zero; pipes/sockets at offset zero remain nonseekable.
    struct stat64 info{};
    if(fstat64(document.fd,&info)!=0)throw std::runtime_error("Cannot inspect selected file");
    if((document.offset||S_ISREG(info.st_mode))&&
       lseek64(document.fd,static_cast<off64_t>(document.offset),SEEK_SET)!=document.offset)
        throw std::runtime_error("Cannot seek selected file");
    if(S_ISFIFO(info.st_mode)||S_ISSOCK(info.st_mode)){
        const auto flags=fcntl(document.fd,F_GETFL);
        if(flags<0||fcntl(document.fd,F_SETFL,flags|O_NONBLOCK)<0)
            throw std::runtime_error("Cannot configure selected file stream");
    }
}
void waitDocument(int fd,short events,const std::atomic<bool>& cancelled) {
    for(;;){
        desktop::requireFileActive(cancelled);
        pollfd item{fd,events,0};
        auto result=poll(&item,1,100);
        if(result<0&&errno==EINTR)continue;
        if(result<0||(item.revents&POLLNVAL))throw std::runtime_error("Selected file stream failed");
        if(result>0)return; // EOF/HUP/error is handled by the following read/write
    }
}
std::string readDocument(uint64_t token,size_t limit,const std::atomic<bool>& cancelled) {
    desktop::requireFileActive(cancelled);
    BorrowedDocument document(token,false);
    configureDocumentStream(document);
    if(document.length>=0&&static_cast<uint64_t>(document.length)>limit)throw desktop::FileTooLarge();
    std::string result;
    if(document.length>=0)result.reserve(static_cast<size_t>(document.length));
    std::array<char,64*1024> block;
    for(;;){
        desktop::requireFileActive(cancelled);
        const bool known=document.length>=0;
        const auto left=known?static_cast<size_t>(document.length)-result.size():limit-result.size()+1;
        if(!left)break; // Respect a declared sub-range, never read adjacent bytes.
        const auto amount=(std::min)(block.size(),left);
        auto n=::read(document.fd,block.data(),amount);
        if(n<0){
            if(errno==EINTR)continue;
            if(errno==EAGAIN||errno==EWOULDBLOCK){waitDocument(document.fd,POLLIN,cancelled);continue;}
            throw std::runtime_error("Cannot read selected file");
        }
        if(!n){
            if(known&&result.size()!=static_cast<size_t>(document.length))
                throw std::runtime_error("Incomplete selected file");
            break;
        }
        if(static_cast<size_t>(n)>limit-result.size())throw desktop::FileTooLarge();
        result.append(block.data(),static_cast<size_t>(n));
    }
    desktop::requireFileActive(cancelled);
    if(!document.close(true))throw std::runtime_error("Selected document provider failed");
    return result;
}
void writeDocument(uint64_t token,std::string_view bytes,const std::atomic<bool>& cancelled) {
    desktop::requireFileActive(cancelled);
    BorrowedDocument document(token,true);
    // ACTION_CREATE_DOCUMENT targets a whole output URI. Never write
    // beyond a provider-declared allocated sub-range.
    if(document.length>=0&&static_cast<uint64_t>(document.length)<bytes.size())
        throw std::runtime_error("Selected output range too small");
    configureDocumentStream(document);
    for(size_t offset=0;offset<bytes.size();){
        desktop::requireFileActive(cancelled);
        const auto amount=(std::min)(size_t(64*1024),bytes.size()-offset);
        auto n=::write(document.fd,bytes.data()+offset,amount);
        if(n<0){
            if(errno==EINTR)continue;
            if(errno==EAGAIN||errno==EWOULDBLOCK){waitDocument(document.fd,POLLOUT,cancelled);continue;}
            throw std::runtime_error("Cannot write selected file");
        }
        if(!n)throw std::runtime_error("Cannot write selected file");
        offset+=static_cast<size_t>(n);
    }
    desktop::requireFileActive(cancelled);
    // Confirm no trailing bytes even for a provider that ignores truncate.
    // A newly created whole regular file must contain exactly the generated
    // package; do not attempt truncation on pipes or provider sub-ranges.
    struct stat64 info{};
    if(!document.offset&&document.length<0&&fstat64(document.fd,&info)==0&&S_ISREG(info.st_mode)&&
       info.st_size>static_cast<off64_t>(bytes.size())&&ftruncate64(document.fd,static_cast<off64_t>(bytes.size()))!=0)
        throw std::runtime_error("Cannot finish selected file");
    if(!document.close(true))throw std::runtime_error("Selected document provider failed");
}
std::shared_ptr<desktop::NativeFile> selectedNativeFile(uint64_t token,std::string name) {
    auto file=std::make_shared<desktop::NativeFile>();
    // Install the release first so exceptions constructing the other
    // callbacks don't leak the Java URI capability.
    file->release=[token]{releaseNativeFile(token);};
    file->cancel=file->release;
    file->remember=[token](bool enabled){
        auto env=Env();
        auto fn=env?method(env,"rememberNativeFile","(JZ)Z"):nullptr;
        if(!fn)return false;
        auto ok=env->CallStaticBooleanMethod(gameClass,fn,jlong(token),jboolean(enabled));
        return !exception(env)&&ok;
    };
    file->name=std::move(name);
    file->read=[token](size_t limit,const std::atomic<bool>& cancelled){return readDocument(token,limit,cancelled);};
    file->write=[token](std::string_view bytes,const std::atomic<bool>& cancelled){writeDocument(token,bytes,cancelled);};
    return file;
}

class Host : public std::enable_shared_from_this<Host> {
    std::unique_ptr<logger::Session> diagnostics;
    std::string pseudoExecutable;
    std::unique_ptr<desktop::Backend> backend;
    std::mutex resourceMutex;
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<desktop::Task> tasks;
    std::thread event;
    bool stopping=false;
    long long document=0;
    std::shared_ptr<desktop::Bridge> bridge;
    uint64_t nextPicker=0;
    std::map<uint64_t,desktop::NativeFileChosen> pickers;
public:
    Host(const std::filesystem::path& data,const std::filesystem::path& internal)
        : diagnostics(std::make_unique<logger::Session>(logger::Process::Desktop,std::map<std::string,std::string>{},internal)),
          pseudoExecutable((data/"casioemu").string()),
          backend(std::make_unique<desktop::Backend>(std::map<std::string,std::string>{{"models",(data/"models").string()},{"max_instances","1"}},pseudoExecutable.c_str())) {}
    void start() {
        event=std::thread([this]{
            for(;;) {
                std::unique_lock lock(mutex);
                changed.wait(lock,[&]{return stopping||!tasks.empty();});
                if(stopping)break;
                auto task=std::move(tasks.front());tasks.pop_front();
                lock.unlock();
                try {task();}catch(const std::exception&) {logger::Warn("Android","Native document callback failed");}
                catch (...) {}
            }
            if(bridge)bridge->close();
            bridge.reset();pickers.clear();
        });
    }
    ~Host(){shutdown();}
    bool post(desktop::Task task) {
        std::lock_guard lock(mutex);
        if(stopping)return false;
        tasks.push_back(std::move(task));changed.notify_one();return true;
    }
    void shutdown() {
        {std::lock_guard lock(mutex);stopping=true;tasks.clear();}
        changed.notify_all();
        if(event.joinable())event.join();
        // Asset requests may still hold a shared Host after Java destroys the
        // Activity. Drain them and retire the runtime/logger synchronously,
        // so a new Activity cannot overlap old worker or listener cleanup.
        std::lock_guard lock(resourceMutex);
        backend.reset();
        diagnostics.reset();
    }
    void openDocument(long long id) {
        post([this,id] {
            if(bridge)bridge->close();
            bridge.reset();pickers.clear();document=id;
            if(!id)return;
            bridge=std::make_shared<desktop::Bridge>(*backend,
                [weak=weak_from_this()](desktop::Task task){if(auto self=weak.lock())self->post(std::move(task));},
                [id](std::string data){deliver(id,data);},external,desktop::Bridge::Share{},
                [weak=weak_from_this(),id](desktop::PickerMode mode,std::string name,desktop::NativeFileChosen chosen){
                    if(mode==desktop::PickerMode::ModelFolder){chosen({{},true});return;}
                    // Game.chooseNativeFile: package, export, text, restored text.
                    const jint kind=mode==desktop::PickerMode::Save?1:mode==desktop::PickerMode::Text?2:
                        mode==desktop::PickerMode::RestoreText?3:0;
                    if(auto self=weak.lock())self->chooseFile(id,kind,std::move(name),std::move(chosen));
                    else chosen({});
                });
        });
    }
    void chooseFile(long long id,jint kind,std::string name,desktop::NativeFileChosen chosen) {
        if(id!=document||!bridge){chosen({});return;}
        const auto request=++nextPicker;
        pickers.emplace(request,std::move(chosen));
        auto env=Env();
        auto fn=env?method(env,"chooseNativeFile","(JJI[B)V"):nullptr;
        if(fn){
            auto suggested=bytes(env,name);
            env->CallStaticVoidMethod(gameClass,fn,jlong(id),jlong(request),kind,suggested);
            if(suggested)env->DeleteLocalRef(suggested);
            if(!exception(env))return;
        }
        auto callback=std::move(pickers.at(request));pickers.erase(request);
        callback({{},true});
    }
    void fileChosen(long long id,uint64_t request,desktop::NativeFileChoice choice) {
        // Capture the retained capability, not a raw fd or path. If the
        // host/doc no longer exists, destruction releases the Java token.
        post([this,id,request,choice=std::move(choice)]() mutable {
            if(id!=document||!bridge)return;
            auto it=pickers.find(request);
            if(it==pickers.end())return;
            auto callback=std::move(it->second);pickers.erase(it);
            callback(std::move(choice));
        });
    }
    void message(long long id,std::string text) {
        post([this,id,text=std::move(text)] {if(id==document&&bridge)bridge->message(text);});
    }
    void packet(long long id,unsigned channel,unsigned nonce) {
        post([this,id,channel,nonce] {if(id==document&&bridge)deliverPacket(id,channel,nonce,bridge->binaryPacket(channel));});
    }
    void foreground(bool active) {
        post([this,active]{backend->setForeground(active);});
    }
    void approval(std::string grant) {
        post([this,grant=std::move(grant)]()mutable{backend->completeAndroidAuthorization(std::move(grant));});
    }
    std::string shortcut(const std::string& folder) {
        std::lock_guard lock(resourceMutex);
        try {return backend?backend->shortcutModel(folder):std::string{};}catch(...){return {};}
    }
    net::Response panel(std::string path,std::string version) {
        net::Request req;req.method="GET";req.path=std::move(path);req.version=std::move(version);
        std::lock_guard lock(resourceMutex);
        if(!backend) {net::Response res;res.status=503;return res;}
        return backend->resource(std::move(req));
    }
};
std::mutex hostMutex;
std::shared_ptr<Host> host;
std::shared_ptr<Host> currentHost(){std::lock_guard lock(hostMutex);return host;}

struct WorkerExit {
    std::function<void()> notify;
    std::filesystem::path logs;
    std::string instance;
};
std::mutex workerMutex;
std::map<uint64_t,WorkerExit> exits;
uint64_t nextWorker=0;
void workerGone(uint64_t token,unsigned long pid,int result) {
    std::optional<WorkerExit> state;
    {
        std::lock_guard lock(workerMutex);
        auto item=exits.find(token);
        if(item!=exits.end()){state=std::move(item->second);exits.erase(item);}
    }
    if(state){
        if(result<0)logger::Warn("Worker","Instance %s PID %lu %s",state->instance.c_str(),pid,
            result==-2?"termination requested by host":"connection lost without exit status");
        else if(result)logger::Error("Worker","Instance %s PID %lu exited with code %d",state->instance.c_str(),pid,result);
        state->notify();
        if(pid)logger::WorkerExited(state->logs,state->instance,pid);
    }
}
void cancelWorker(uint64_t token) {
    auto env=Env();if(!env)return;
    auto fn=method(env,"cancelWorkerFromNative","(J)V");if(!fn)return;
    env->CallStaticVoidMethod(gameClass,fn,jlong(token));exception(env);
}
} // namespace

JNIEnv* Env() {thread_local Attachment attachment;return attachment.env;}
jclass GameClass(JNIEnv* env) {return gameClass?static_cast<jclass>(env->NewLocalRef(gameClass)):nullptr;}
const std::filesystem::path& PluginsDirectory(){return pluginRoot;}
void Vibrate(unsigned milliseconds) {
    auto env=Env();if(!env)return;
    auto fn=method(env,"nativeVibrate","(J)V");if(fn)env->CallStaticVoidMethod(gameClass,fn,jlong(milliseconds));
    exception(env);
}
bool CreateShortcut(const std::filesystem::path& model,const std::string& name,const std::string& icon) {
    auto env=Env();if(!env)return false;
    auto fn=method(env,"pinShortcutFromNative","([B[B[B)Z");if(!fn)return false;
    auto a=bytes(env,model.string()),b=bytes(env,name),c=bytes(env,icon);
    auto saved=env->CallStaticBooleanMethod(gameClass,fn,a,b,c)==JNI_TRUE;
    for(auto x:{a,b,c})if(x)env->DeleteLocalRef(x);
    return !exception(env)&&saved;
}
std::string PickShortcutIcon() {
    auto env=Env();if(!env)return {};
    auto fn=method(env,"pickShortcutIconFromNative","()[B");if(!fn)return {};
    auto result=static_cast<jbyteArray>(env->CallStaticObjectMethod(gameClass,fn));
    if(exception(env))return {};
    auto value=read(env,result);if(result)env->DeleteLocalRef(result);return value;
}
} // namespace casioemu::android

namespace casioemu {
bool LaunchAndroidCore(const std::string& id, WorkerPipe& parent,std::function<void()> exited,std::function<void()>* cancel) {
    using namespace android;
    auto make=[](PipeEnd& input,PipeEnd& output) {
        int fds[2];if(pipe2(fds,O_CLOEXEC))return false;
        input.value=fds[0];output.value=fds[1];return true;
    };
    WorkerPipe child;
    if(!make(child.input,parent.output)||!make(parent.input,child.output))return false;
    const auto logs=logger::SessionDirectory();
    uint64_t token;
    {
        std::lock_guard lock(workerMutex);
        token=++nextWorker;
        exits.emplace(token,WorkerExit{std::move(exited),logs,id});
    }
    auto env=Env();
    auto fn=env?method(env,"launchWorkerFromNative","(IIJ[B[B)Z"):nullptr;
    bool started=false;
    if(fn) {
        auto instance=bytes(env,id),directory=bytes(env,logs.string());
        started=env->CallStaticBooleanMethod(gameClass,fn,jint(child.input.value),jint(child.output.value),
            jlong(token),instance,directory)==JNI_TRUE;
        if(instance)env->DeleteLocalRef(instance);if(directory)env->DeleteLocalRef(directory);
        if(exception(env))started=false;
    }
    if(!started){
        std::lock_guard lock(workerMutex);exits.erase(token);return false;
    }
    if(cancel)*cancel=[token]{cancelWorker(token);};
    return true;
}
} // namespace casioemu

using namespace casioemu;
using namespace casioemu::android;
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* machine,void*) {
    JNIEnv* env=nullptr;
    if(machine->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6)!=JNI_OK)return JNI_ERR;
    auto cls=env->FindClass("com/tele/u8emulator/Game");
    if(!cls)return JNI_ERR;
    gameClass=static_cast<jclass>(env->NewGlobalRef(cls));env->DeleteLocalRef(cls);
    if(!gameClass)return JNI_ERR;
    vm=machine;std::signal(SIGPIPE,SIG_IGN);
    return JNI_VERSION_1_6;
}
#define GAME_JNI(name) Java_com_tele_u8emulator_Game_##name

extern "C" JNIEXPORT jboolean JNICALL GAME_JNI(nativeCreate)(JNIEnv* env,jclass,jbyteArray data,jbyteArray internal,jbyteArray plugins) {
    try {
        auto working=std::filesystem::path(read(env,data));
        auto privateDirectory=std::filesystem::path(read(env,internal));
        std::filesystem::current_path(working);
        pluginRoot=read(env,plugins);
        auto value=std::make_shared<Host>(working,privateDirectory);
        value->start();
        std::lock_guard lock(hostMutex);host=std::move(value);return JNI_TRUE;
    }catch(...){logger::Error("Android","Cannot initialize native application runtime");return JNI_FALSE;}
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeDestroy)(JNIEnv*,jclass) {
    std::shared_ptr<Host> value;
    {std::lock_guard lock(hostMutex);value=std::move(host);}
    if(value)value->shutdown();
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeDocument)(JNIEnv*,jclass,jlong id) {
    if(auto value=currentHost())value->openDocument(id);
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeMessage)(JNIEnv* env,jclass,jlong id,jbyteArray message) {
    if(auto value=currentHost())value->message(id,read(env,message));
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativePacket)(JNIEnv*,jclass,jlong id,jint channel,jint nonce) {
    if(auto value=currentHost())value->packet(id,static_cast<unsigned>(channel),static_cast<unsigned>(nonce));
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeFileChosen)(JNIEnv* env,jclass,jlong id,jlong request,jlong token,jbyteArray name,jint status) {
    desktop::NativeFileChoice choice;
    try {
        if(status==1&&token>0){
            auto display=read(env,name);
            if(exception(env))throw std::runtime_error("Invalid file name");
            choice.file=selectedNativeFile(static_cast<uint64_t>(token),std::move(display));
        }else {
            if(token>0)releaseNativeFile(static_cast<uint64_t>(token));
            choice.failed=status!=0;
        }
    }catch(...){
        if(token>0)releaseNativeFile(static_cast<uint64_t>(token));
        choice.failed=true;
    }
    if(auto value=currentHost())value->fileChosen(id,static_cast<uint64_t>(request),std::move(choice));
    // A stale callback without a live host still releases the selected URI.
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeForeground)(JNIEnv*,jclass,jboolean active) {
    if(auto value=currentHost())value->foreground(active);
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeApproval)(JNIEnv* env,jclass,jbyteArray grant) {
    if(auto value=currentHost())value->approval(read(env,grant));
}
extern "C" JNIEXPORT jbyteArray JNICALL GAME_JNI(nativeShortcut)(JNIEnv* env,jclass,jbyteArray folder) {
    if(auto value=currentHost())return bytes(env,value->shortcut(read(env,folder)));
    return nullptr;
}
extern "C" JNIEXPORT jobject JNICALL GAME_JNI(nativePanel)(JNIEnv* env,jclass,jbyteArray path,jbyteArray revision) {
    try {
        auto value=currentHost();if(!value)return nullptr;
        auto res=value->panel(read(env,path),read(env,revision));
        auto output=desktop::responseBytes(res);
        auto content=res.headers.find("Content-Type");
        auto mime=env->NewStringUTF(content==res.headers.end()?"application/octet-stream":content->second.c_str());
        auto body=bytes(env,output);
        auto cls=env->FindClass("com/tele/u8emulator/Game$NativeResource");
        if(!cls||exception(env))return nullptr;
        auto ctor=env->GetMethodID(cls,"<init>","(ILjava/lang/String;[B)V");
        auto result=ctor?env->NewObject(cls,ctor,jint(res.status),mime,body):nullptr;
        env->DeleteLocalRef(cls);if(mime)env->DeleteLocalRef(mime);if(body)env->DeleteLocalRef(body);
        return result;
    }catch(...){return nullptr;}
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeWebError)(JNIEnv*,jclass,jboolean mainFrame,jint code) {
    logger::Warn("WebView","Android %s failed (code %d)",mainFrame?"navigation":"resource",int(code));
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeRendererExited)(JNIEnv*,jclass,jboolean crashed,jboolean closing,jboolean repeated) {
    const char* action=closing?"activity closing":repeated?"repeated exit, automatic recovery stopped":"recreating view";
    logger::Error("WebView","Android renderer exited (crash=%d), %s",int(crashed),action);
}
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeWorkerExited)(JNIEnv*,jclass,jlong token,jint pid,jint result) {
    workerGone(static_cast<uint64_t>(token),static_cast<unsigned long>(pid),result);
}
extern "C" JNIEXPORT jint JNICALL GAME_JNI(nativeRunWorker)(JNIEnv* env,jclass,jint input,jint output,
    jbyteArray data,jbyteArray internal,jbyteArray plugins,jbyteArray id,jbyteArray logDirectory) {
    WorkerPipe link;link.input.value=input;link.output.value=output;
    try {
        logger::Session logs(logger::Process::Worker,{{"log_instance",read(env,id)},
            {"log_session",read(env,logDirectory)}},read(env,internal));
        try {
            if(input<0||output<0||input==output)throw std::runtime_error("invalid descriptors");
            fcntl(input,F_SETFD,FD_CLOEXEC);fcntl(output,F_SETFD,FD_CLOEXEC);
            auto working=std::filesystem::path(read(env,data));
            std::filesystem::current_path(working);pluginRoot=read(env,plugins);
            int result=server::runWorker(std::move(link),(working/"casioemu").c_str());
            if(result)logger::Error("Worker","Worker stopped with status %d",result);
            return result;
        }catch(...){logger::Error("Worker","Android worker failed");return 1;}
    }catch(...){logger::Error("Worker","Android worker initialization failed");return 1;}
}

extern "C" JNIEXPORT jstring JNICALL GAME_JNI(nativeAbi)(JNIEnv* env,jclass) {
#if defined(__aarch64__)
    return env->NewStringUTF("arm64-v8a");
#elif defined(__arm__)
    return env->NewStringUTF("armeabi-v7a");
#elif defined(__x86_64__)
    return env->NewStringUTF("x86_64");
#elif defined(__i386__)
    return env->NewStringUTF("x86");
#else
#error Unsupported Android native ABI
#endif
}
