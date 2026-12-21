#include "Plugin.hpp"
#include "script.hpp"
#include <uv.h>
#include <memory>

namespace plugin {
namespace {
// Each instance has its own loop. Only poll it between emulation batches.
// Limit reads per tick so a printing script cannot starve the CPU or the UI.
struct Interpreter {
    uv_loop_t loop{};
    uv_pipe_t input{}, output{};
    uv_process_t child{};
    char buffer[8192];
    std::string incoming;
    bool exited=false, failed=false, started=false;

    static void check(int status) {
        if (status<0) throw std::runtime_error(uv_strerror(status));
    }

    Interpreter() { check(uv_loop_init(&loop)); }

    void start() {
#ifdef _WIN32
        char python[]="python.exe";
#else
        char python[]="python3";
#endif
        char isolated[]="-I", unbuffered[]="-u", option[]="-X", utf[]="utf8", command[]="-c";
        char* args[]={python,isolated,unbuffered,option,utf,command,script,nullptr};
        check(uv_pipe_init(&loop,&input,0));
        check(uv_pipe_init(&loop,&output,0));
        uv_stdio_container_t io[3]{};
        io[0].flags=uv_stdio_flags(UV_CREATE_PIPE|UV_READABLE_PIPE);
        io[0].data.stream=reinterpret_cast<uv_stream_t*>(&input);
        io[1].flags=uv_stdio_flags(UV_CREATE_PIPE|UV_WRITABLE_PIPE);
        io[1].data.stream=reinterpret_cast<uv_stream_t*>(&output);
        uv_process_options_t opts{};
        opts.file=python;
        opts.args=args;
        opts.stdio=io;
        opts.stdio_count=3;
        opts.flags=UV_PROCESS_WINDOWS_HIDE;
        opts.exit_cb=[](uv_process_t* p,int64_t,int){static_cast<Interpreter*>(p->data)->exited=true;};
        child.data=output.data=this;
        check(uv_spawn(&loop,&child,&opts));
        started=true;
    }

    ~Interpreter() {
        if (started && !exited) {
            uv_process_kill(&child,SIGKILL);
            while (!exited && uv_run(&loop,UV_RUN_ONCE)) {}
        }
        uv_walk(&loop,[](uv_handle_t* h,void*){if(!uv_is_closing(h)) uv_close(h,nullptr);},nullptr);
        uv_run(&loop,UV_RUN_DEFAULT);
        uv_loop_close(&loop);
    }

    struct Write : uv_write_t { std::string bytes; };
    void send(const Json& message) {
        auto pending=std::make_unique<Write>();
        pending->bytes=message.dump()+"\n";
        auto buf=uv_buf_init(pending->bytes.data(),unsigned(pending->bytes.size()));
        pending->data=this;
        check(uv_write(pending.get(),reinterpret_cast<uv_stream_t*>(&input),&buf,1,
            [](uv_write_t* w,int status){
                if (status<0) static_cast<Interpreter*>(w->data)->failed=true;
                delete static_cast<Write*>(w);
            }));
        pending.release();
    }

    void poll() {
        auto pipe=reinterpret_cast<uv_stream_t*>(&output);
        if (!uv_is_active(reinterpret_cast<uv_handle_t*>(pipe)) && incoming.size()<32768)
            check(uv_read_start(pipe,[](uv_handle_t* h,size_t,uv_buf_t* buf){
                auto& self=*static_cast<Interpreter*>(h->data);
                *buf=uv_buf_init(self.buffer,sizeof self.buffer);
            },[](uv_stream_t* stream,ssize_t n,const uv_buf_t* buf){
                auto& self=*static_cast<Interpreter*>(stream->data);
                if (n<0) self.failed=true;
                if (n>0) self.incoming.append(buf->base,n);
                uv_read_stop(stream);
            }));
        uv_run(&loop,UV_RUN_NOWAIT);
        if (failed || exited) throw std::runtime_error("Python exited");
    }
};

struct Console {
    std::unique_ptr<Interpreter> python;
    std::string output;
    bool running=false, watching=false, dirty=true;
    uint64_t timeoutNs=500000000;
    unsigned refreshHz=10;
    void schedule(Host host) {
        host.request("tick",!python?0:running?1:100);
    }

    void append(const std::string& text) {
        dirty=true;
        output+=text;
        if (output.size()>32768) {
            size_t first=output.size()-24576;
            while ((output[first]&0xc0)==0x80) ++first;
            output.erase(0,first);
        }
    }

    void stop(Host host) {
        python.reset();
        dirty=true;
        schedule(host);
        running=false;
        if (watching) host.request("hooks",Json::array());
        watching=false;
        host.request("release");
    }

    Json poll(Host host) {
        if (!python) return nullptr;
        python->poll();
        auto& lines=python->incoming;
        for (int count=0;count<64;++count) {
            auto end=lines.find('\n');
            if (end==std::string::npos) {
                if (lines.size()>=32768) throw std::runtime_error("Oversized Python message");
                break;
            }
            auto packet=Json::parse(lines.begin(),lines.begin()+end);
            lines.erase(0,end+1);
            if (packet.contains("answer")) return packet.at("answer");
            if (packet.contains("output")) append(packet.at("output"));
            else if (packet.contains("done")) {
                running=false;
                dirty=true;
                schedule(host);
                if (packet.value("failed",false)) host.request("release");
            }
            else {
                Json reply;
                try {
                    auto& method=packet.at("method").get_ref<const std::string&>();
                    reply["result"]=host.request(method.c_str(),packet.at("args"));
                    if (method=="hooks") {watching=!packet.at("args").empty();dirty=true;}
                } catch (const std::exception& e) { reply={{"error",e.what()}}; }
                // A nested interrupt callback may have timed out and closed the child.
                if (!python) return nullptr;
                reply["channel"]=packet.at("channel");
                python->send(reply);
            }
        }
        return nullptr;
    }

    Json event(Host host,const Json& packet) {
        if (!python) return nullptr;
        python->send(packet);
        const auto start=uv_hrtime();
        while (python) {
            // A callback can itself query the CPU or change its subscriptions.
            auto answer=poll(host);
            if (!answer.is_null()) return answer;
            auto elapsed=uv_hrtime()-start;
            if (elapsed>timeoutNs) throw std::runtime_error("Callback timed out: "+packet.at("event").get<std::string>());
            if (elapsed>1000000) uv_sleep(1);
        }
        return nullptr;
    }

    void run(const std::string& source,bool single) {
        if (running || source.empty()) return;
        if (single && source=="clear") { output.clear(); return; }
        if (!python) {
            python=std::make_unique<Interpreter>();
            python->start();
        }
        if (single) append(">>> "+source+"\n");
        python->send({{"source",source},{"mode",single?"single":"exec"}});
        running=true;
    }

    Json state() const { return {{"output",output},{"running",running},{"watching",watching}}; }
};
}

Json invoke(Host host,std::string_view method,const Json& args) {
    static Console console;
    if (method=="init") {
        console.timeoutNs=args.at("timeoutMs").get<uint64_t>()*1000000;
        console.refreshHz=args.at("refreshHz");
        return {{"localOnly",true},{"tab",{{"renderer","divkit"},{"title","name"},{"stream",true}}}};
    }
    if (method=="shutdown") {console.stop(host);return nullptr;}
    if (method=="sample") {
        if (args.at("key")!="console") throw std::invalid_argument("Unknown console stream");
        if (!console.dirty) return nullptr;
        console.dirty=false;
        return console.state();
    }
    try {
        if (method=="tick") return console.poll(host);
        if (method=="event") return console.event(host,args);
        auto action=args.at("action");
        if (action=="open") return {{"document",host.request("card")},{"variables",console.state()},
            {"stream",{{"hz",console.refreshHz},{"key","console"}}},
            {"strings",{{"run","run"},{"stop","CallAnalysis.Stop"},{"clear","CallAnalysis.Clear"},
                        {"sourceLabel","source"},{"outputLabel","RopCompiler.OutputTitle"}}}};
        console.dirty=true;
        if (action=="stop") console.stop(host);
        else if (action=="clear") console.output.clear();
        else if (action=="run" || action=="command")
            console.run(args.at("values").at("source"),action=="command");
        console.schedule(host);
    } catch (const std::exception& e) {
        console.stop(host);
        console.append(std::string("Python: ")+e.what()+"\n");
        if (method=="event") return nullptr;
    }
    return {{"variables",console.state()}};
}
}
