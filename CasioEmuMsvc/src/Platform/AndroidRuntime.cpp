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
    auto data=packet?bytes(env,*packet):nullptr;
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
            bridge.reset();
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
            bridge.reset();document=id;
            if(!id)return;
            bridge=std::make_shared<desktop::Bridge>(*backend,
                [weak=weak_from_this()](desktop::Task task){if(auto self=weak.lock())self->post(std::move(task));},
                [id](std::string data){deliver(id,data);},external);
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
void workerGone(uint64_t token,unsigned long pid) {
    std::optional<WorkerExit> state;
    {
        std::lock_guard lock(workerMutex);
        auto item=exits.find(token);
        if(item!=exits.end()){state=std::move(item->second);exits.erase(item);}
    }
    if(state){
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
extern "C" JNIEXPORT void JNICALL GAME_JNI(nativeWorkerExited)(JNIEnv*,jclass,jlong token,jint pid) {
    workerGone(static_cast<uint64_t>(token),static_cast<unsigned long>(pid));
}
extern "C" JNIEXPORT jint JNICALL GAME_JNI(nativeRunWorker)(JNIEnv* env,jclass,jint input,jint output,
    jbyteArray data,jbyteArray internal,jbyteArray plugins,jbyteArray id,jbyteArray logDirectory) {
    WorkerPipe link;link.input.value=input;link.output.value=output;
    try {
        if(input<0||output<0||input==output)return 1;
        fcntl(input,F_SETFD,FD_CLOEXEC);fcntl(output,F_SETFD,FD_CLOEXEC);
        auto working=std::filesystem::path(read(env,data));
        std::filesystem::current_path(working);pluginRoot=read(env,plugins);
        logger::Session logs(logger::Process::Worker,{{"log_instance",read(env,id)},
            {"log_session",read(env,logDirectory)}},read(env,internal));
        return server::runWorker(std::move(link),(working/"casioemu").c_str());
    }catch(...){logger::Error("Worker","Android worker failed");return 1;}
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
