// Synthetic, standalone logger fixture: no SDL, models or private data.
#include "Platform/Diagnostics.hpp"
#include <iostream>
#include <thread>
#include <optional>
#if defined(__linux__)
#include <spawn.h>
#include <sys/wait.h>
#include <cerrno>
extern char** environ;
#endif
using namespace casioemu;
int main(int argc,char** argv) {
    if(argc<2)return 2;
    const std::string role=argv[1];
#if defined(__linux__)
    if(role=="fdcheck") {
        for(const auto& item:std::filesystem::directory_iterator("/proc/self/fd")) {
            std::error_code ec;
            const auto path=std::filesystem::read_symlink(item.path(),ec).string();
            if(!ec&&path.find("/logs/session-")!=std::string::npos)return 1;
        }
        return 0;
    }
#endif
    std::map<std::string,std::string> args;
    if(role=="worker"||role=="worker-wait"){
        if(role=="worker-wait"){
            std::cout<<"WAIT"<<std::endl;std::string go;
            if(!std::getline(std::cin,go)||go!="go")return 2;
        }
        if(argc!=4)return 2;
        args["log_session"]=argv[2];args["log_instance"]=argv[3];
    }else if(role=="headless-file")args["log_file"]="1";
    logger::Session logs(role.starts_with("worker")?logger::Process::Worker:
        role.starts_with("headless")?logger::Process::Headless:logger::Process::Desktop,args);
    std::cout<<"SESSION "<<logger::SessionDirectory().string()<<std::endl;
    auto write=[](unsigned count){
        const std::string padding(1800,'x');
        for(unsigned i=0;i<count;++i)logger::Info("Fixture","record %u %s",i,padding.c_str());
    };
    auto exportTo=[](const std::string& path){
        auto snapshot=logger::ExportLogs();
        std::ofstream out(path,std::ios::binary);out.exceptions(std::ios::badbit|std::ios::failbit);
        out<<snapshot.file->rdbuf();out.close();
        return snapshot.size;
    };
    std::optional<logger::Export> held;
    std::string line;
    while(std::getline(std::cin,line))try{
        if(line=="stop")break;
        if(line.starts_with("mark "))logger::Info("Fixture","%s",line.substr(5).c_str());
        else if(line=="debug")logger::Debug("Fixture","DEBUG_MARKER");
        else if(line.starts_with("write "))write(std::stoul(line.substr(6)));
        else if(line.starts_with("export "))exportTo(line.substr(7));
        else if(line=="hold")held=logger::ExportLogs();
        else if(line=="release")held.reset();
        else if(line=="open"){if(!logger::OpenLogDirectory())throw std::runtime_error("open failed");}
#if defined(__linux__)
        else if(line=="child-fds") {
            pid_t pid;char mode[]="fdcheck";char* child[]={argv[0],mode,nullptr};
            if(posix_spawnp(&pid,argv[0],nullptr,nullptr,child,environ))throw std::runtime_error("spawn failed");
            int status=0;pid_t ended;
            do{ended=waitpid(pid,&status,0);}while(ended<0&&errno==EINTR);
            if(ended!=pid||!WIFEXITED(status)||WEXITSTATUS(status)!=0)throw std::runtime_error("inherited log descriptor");
        }
#endif
        else if(line.starts_with("parallel ")){
            std::jthread writer([&]{write(14000);});
            exportTo(line.substr(9));
        }else return 2;
        std::cout<<"OK"<<std::endl;
    }catch(const std::exception&){std::cout<<"UNAVAILABLE"<<std::endl;}
}
