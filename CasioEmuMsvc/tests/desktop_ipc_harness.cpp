// Standalone test frontend for the real Backend/Bridge classes. Link against
// the pure-server objects, replacing only Server/main.cpp. Test input/output
// use stdio so this fake window host never needs a network listener.
#include "WebView/Bridge.hpp"
#include "Online/OnlineLoopbackServer.h"
#include <iostream>
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace casioemu::desktop;
int main(int argc,char** argv) try {
    if (argc==2 && std::string_view(argv[1])=="callback") {
        casioemu::OnlineLoopbackServer listener;
        std::cout<<listener.RedirectUri()<<std::endl;
        std::string command;
        if (std::getline(std::cin,command) && command=="grant") {
            for (int i=0;i<100 && !listener.Completed();++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (!listener.Completed() || listener.ApprovalGrant()!="fixture-grant") return 2;
        }
        listener.Stop();
        std::cout<<"closed"<<std::endl;
        return 0;
    }
    if (argc!=4 && argc!=5) throw std::runtime_error("usage: ipc-harness pure-server models webroot [picker-fixtures]");
    NativeFilePicker picker;
    if(argc==5){
        picker=[root=std::filesystem::path(argv[4])](PickerMode mode,std::string,NativeFileChosen done){
            if(mode==PickerMode::ModelFolder)done({selectedPath(root/"picked-model",mode)});
            else if(mode==PickerMode::Text)done({selectedPath(root/"watched.txt",mode)});
            else done({});
        };
    }
    // Workers can log to stdout during startup/shutdown. Give the harness
    // a private output descriptor and route normal diagnostics to stderr.
#ifdef _WIN32
    const int output=_dup(1);
    if (output<0 || !SetHandleInformation(reinterpret_cast<HANDLE>(_get_osfhandle(output)),HANDLE_FLAG_INHERIT,0) ||
        _dup2(2,1)!=0) throw std::runtime_error("Cannot capture test output");
    auto* out=_fdopen(output,"w");
#else
    const int output=fcntl(STDOUT_FILENO,F_DUPFD_CLOEXEC,8);
    if (output<0 || dup2(STDERR_FILENO,STDOUT_FILENO)<0) throw std::runtime_error("Cannot capture test output");
    auto* out=fdopen(output,"w");
#endif
    if (!out) throw std::runtime_error("Cannot write test output");
    const std::unique_ptr<FILE,decltype(&fclose)> stream(out,fclose);
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping=false;
    std::deque<Task> queue;
    auto schedule=[&](Task task) {
        std::lock_guard lock(mutex);
        if (stopping) return;
        queue.push_back(std::move(task));
        wake.notify_one();
    };
    Backend backend({{"models",argv[2]},{"webroot",argv[3]}},argv[1]);
    std::map<std::string,std::shared_ptr<Bridge>> windows;
    auto publish=[out](const Json& value){
        auto line=value.dump();
        std::fwrite(line.data(),1,line.size(),out);
        std::fputc('\n',out);
        std::fflush(out);
    };
    std::thread input([&] {
        for (std::string line;std::getline(std::cin,line);) schedule([&,line=std::move(line)] {
            const auto q=Json::parse(line);
            const auto window=q.value("window","main");
            auto& bridge=windows[window];
            if (!bridge) bridge=std::make_shared<Bridge>(backend,schedule,[publish,window](std::string payload) {
                publish({{"window",window},{"message",Json::parse(payload)}});
            },[](const std::string&){return false;},Bridge::Share{},picker);
            if (q.contains("resource")) {
                bridge->resource(q.at("resource"),[publish,request=q.at("request")](casioemu::net::Response res) {
                    publish({{"request",request},{"status",res.status},{"headers",res.headers},
                        {"binary",Json::binary(std::vector<uint8_t>(res.body.begin(),res.body.end()))}});
                });
            } else if (q.value("close",false)) {
                bridge->close();
                windows.erase(window);
            } else bridge->message(q.at("message").get_ref<const std::string&>());
        });
        schedule([&] {
            std::lock_guard lock(mutex);
            stopping=true;
        });
    });
    publish({{"ready",true}});
    for (;;) {
        std::unique_lock lock(mutex);
        wake.wait(lock,[&]{return !queue.empty() || stopping;});
        if (stopping) break;
        auto job=std::move(queue.front());
        queue.pop_front();
        lock.unlock();
        try {job();} catch (const std::exception& e) {publish({{"error",e.what()}});}
    }
    input.join();
    for (auto& [_,bridge]:windows) bridge->close();
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<std::endl;
    return 1;
}
