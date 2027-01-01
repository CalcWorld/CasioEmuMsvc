#include "Platform/Diagnostics.hpp"
#define NOMINMAX
#include "Bridge.hpp"
#include "../Platform/ModelShortcut.hpp"
#include "../Server/Protocol.hpp"
#include "../Server/Base64.hpp"
#ifdef __ANDROID__
#include "Platform/AndroidPlatform.hpp"
#endif
#include <array>
#include <algorithm>
#include <csignal>
#ifdef _WIN32
#include <windows.h>
#endif

namespace casioemu::desktop {
namespace {
using base64::fromBase64;
using base64::toBase64;

net::Response error(int status,const char* code) {
    net::Response res;
    res.status=status;
    res.set_content(Json{{"error",code}}.dump(),"application/json");
    return res;
}

bool instanceId(std::string_view id) {
    return !id.empty() && id.size()<=20 && id.find_first_not_of("0123456789")==id.npos;
}

net::Request asset(std::string uri) {
    net::Request req;
    req.method="GET";
    // WebKit custom-scheme loaders can retain the document fragment.
    // Like HTTP, serve the resource using only its path and real query.
    if (auto hash=uri.find('#');hash!=uri.npos) uri.resize(hash);
    auto query=uri.find('?');
    req.path=uri.substr(0,query);
    if (query!=uri.npos && uri.substr(query+1,2)=="v=") req.version=uri.substr(query+3);
    return req;
}
}

Backend::Backend(const std::map<std::string,std::string>& args,const char* exe)
    : executable(exe),runtime(server::RuntimeConfig(args,exe,true),executable.c_str(),0) {
#ifndef _WIN32
    std::signal(SIGPIPE,SIG_IGN);
#endif
    runtime.startListeners();
    try {
        for (int i=0;i<4;++i) workers.emplace_back([this] {
            for (;;) {
                std::unique_lock lock(jobsMutex);
                available.wait(lock,[&]{return closed || !jobs.empty();});
                if (closed) return;
                auto task=std::move(jobs.front());
                jobs.pop_front();
                lock.unlock();
                try {task();} catch (...) { /* Never throw out of a background callback. */ }
            }
        });
    } catch (...) {
        { std::lock_guard lock(jobsMutex);closed=true; }
        available.notify_all();
        for (auto& thread:workers) thread.join();
        throw;
    }
}

Backend::~Backend() {
    { std::lock_guard lock(jobsMutex);closed=true; }
    available.notify_all();
    for (auto& thread:workers) thread.join();
}
bool Backend::enqueue(Task job) {
    std::lock_guard lock(jobsMutex);
    if (closed || jobs.size()>=64) return false;
    jobs.push_back(std::move(job));
    available.notify_one();
    return true;
}
// Host lifecycle operations bypass the ordinary request quota.
void Backend::enqueueControl(Task job) {
    std::lock_guard lock(jobsMutex);
    jobs.push_back(std::move(job));
    available.notify_one();
}
server::Selection Backend::selected() { return runtime.selected(true); }
net::Response Backend::request(net::Request req) {
    // This operation is deliberately native-only and resolves the fixed
    // application log directory, never a path supplied by the caller.
    if(req.method=="POST" && req.path=="/api/desktop/logs/open") {
        if(!req.body.empty())return error(400,"invalid");
        if(!logger::OpenLogDirectory())return error(503,"diagnostics-unavailable");
        net::Response reply;reply.status=204;return reply;
    }
    // Only IPC can invoke desktop actions. Resolve the launch target from the catalog.
    if (req.path=="/api/desktop/actions" && req.method=="GET") {
        Json actions=Json::array();
#if defined(CASIOEMU_WEBVIEW_WINDOWS) || defined(CASIOEMU_WEBVIEW_LINUX) || defined(__ANDROID__)
        actions.push_back("shortcut");
#ifdef CASIOEMU_WEBVIEW_WINDOWS
        actions.push_back("reveal");
#endif
#endif
        net::Response reply;
        reply.set_content(actions.dump(),"application/json");
        return reply;
    }
#if defined(CASIOEMU_WEBVIEW_WINDOWS) || defined(CASIOEMU_WEBVIEW_LINUX) || defined(__ANDROID__)
    if (req.method=="POST" && req.path=="/api/desktop/actions") {
        auto data=Json::parse(req.body,nullptr,false);
        if (!data.is_object() || !data["id"].is_string() || !data["action"].is_string())
            return error(400,"invalid");
        auto folder=runtime.localModelFolder(data["id"].get<std::string>());
        if (folder.empty()) return error(404,"not-found");
        net::Response reply;
        if (data["action"]=="pick-icon") {
#ifndef __ANDROID__
            reply.set_content(PickShortcutIcon(),"text/plain");
            return reply;
#else
            reply.set_content(android::PickShortcutIcon(),"text/plain");
            return reply;
#endif
        }
#ifdef CASIOEMU_WEBVIEW_WINDOWS
        if (data["action"]=="reveal") return RevealModel(folder) ? reply : error(500,"open-failed");
#endif
        if (data["action"]!="shortcut" || !data["name"].is_string() || !data["icon"].is_string())
            return error(400,"invalid");
#ifdef __ANDROID__
        if(!android::CreateShortcut(folder,data["name"],data["icon"]))return error(400,"shortcut-failed");
        reply.set_content("pending","text/plain");
        return reply;
#else
        return CreateDesktopShortcut(folder,data["name"],data["icon"]) ? reply : error(400,"shortcut-failed");
#endif
    }
#endif
    return runtime.desktopRequest(std::move(req));
}
net::Response Backend::resource(net::Request req) { return runtime.desktopResource(std::move(req)); }
net::Session Backend::connect(std::string id,net::Wake wake) {
    return runtime.desktopConnect(std::move(id),std::move(wake));
}
void Backend::stop(std::string id) {
    enqueueControl([this,id=std::move(id)] {runtime.stopInstance(id);});
}
void Backend::cancelAuthorization() {
    enqueueControl([this] {runtime.cancelAuthorization();});
}
bool Backend::canOpenVerification(std::string_view url) { return runtime.canOpenVerification(url); }
#ifdef __ANDROID__
std::string Backend::shortcutModel(const std::filesystem::path& folder) { return runtime.shortcutModel(folder); }
void Backend::setForeground(bool active) { runtime.setForeground(active); }
void Backend::completeAndroidAuthorization(std::string grant) {
    enqueueControl([this,grant=std::move(grant)] {runtime.completeAndroidAuthorization(grant);});
}
#endif

std::string responseBytes(net::Response& res) {
    if (!res.staticBody.empty()) return std::string(res.staticBody);
    if (!res.file) return std::move(res.body);
    std::string bytes(res.fileSize,'\0');
    if (res.fileSize && !res.file->read(bytes.data(),bytes.size())) throw std::runtime_error("Cannot read resource");
    return bytes;
}

Bridge::~Bridge() { close(); }
void Bridge::emit(const Json& value) {
    if (!closed) send(value.dump(-1,' ',false,Json::error_handler_t::replace));
}
void Bridge::response(unsigned id,net::Response value) {
    if (closed || !pending.erase(id)) return;
    if(value.status>=500)logger::Warn("IPC","Request %u failed (status %d)",id,value.status);
    auto length=value.body.size();
    if (length) downloads.emplace(id,Download{std::move(value.body)});
    emit({{"type","reply"},{"id",id},{"status",value.status},{"headers",value.headers},{"length",length}});
}
void Bridge::submit(unsigned id,net::Request req) {
    auto weak=weak_from_this();
    auto post=schedule;
    auto& target=backend;
    const bool fileCapability=bool(picker)&&req.method=="GET"&&req.path=="/api/desktop/actions";
    if (!backend.enqueue([weak,post,&target,id,fileCapability,req=std::move(req)]() mutable {
        net::Response result;
        try {
            if (req.method=="GET" && req.path.substr(0,req.path.find('?')).ends_with("/panel"))
                result=target.resource(asset(req.path));
            else result=target.request(std::move(req));
            if (result.file || !result.staticBody.empty()) result.body=responseBytes(result);
            if(fileCapability&&result.status==200){
                auto actions=Json::parse(result.body);
                if(actions.is_array()){
                    actions.push_back("native-files");
                    result.set_content(actions.dump(),"application/json");
                }
            }
        } catch (...) {result=error(500,"internal");}
        post([weak,id,result=std::move(result)]() mutable {
            if (auto active=weak.lock()) active->response(id,std::move(result));
        });
    })) response(id,error(503,"busy"));
}

void Bridge::request(unsigned id,const Json& msg) {
    net::Request req;
    req.path=msg.at("path");
    req.method=msg.at("method");
    auto length=msg.at("length").get<size_t>();
    if (!req.path.starts_with("/api/") || req.path.size()>net::maxPathBytes ||
        (req.method!="GET" && req.method!="POST" && req.method!="PUT" && req.method!="DELETE"))
        throw std::invalid_argument("Invalid request");
    if (length>net::requestBodyLimit(req.path)) {
        pending.insert(id);
        response(id,error(413,"payload-too-large"));
        return;
    }
    if (msg.contains("headers")) {
        const auto& headers=msg.at("headers");
        if (!headers.is_object() || headers.size()>3) throw std::invalid_argument("Invalid headers");
        for (auto& [key,value]:headers.items()) {
            if (key!="content-type" && key!="x-casioemu-package-name" && key!="x-casioemu-package-password")
                throw std::invalid_argument("Invalid header");
            req.headers.emplace(key,fromBase64(value.get_ref<const std::string&>(),2048));
        }
    }
    if (length) {
        const auto uploadBlock=msg.value("largeUpload",false)?mobileUploadBlock:block;
        uploads.emplace(id,Upload{std::move(req),length,uploadBlock});
        emit({{"type","ack"},{"id",id},{"chunkSize",uploadBlock}});
    } else {
        pending.insert(id);
        submit(id,std::move(req));
    }
}

bool Bridge::currentFileJob(unsigned id,const std::shared_ptr<FileJob>& job) const {
    auto it=fileJobs.find(id);
    return !closed&&pending.contains(id)&&it!=fileJobs.end()&&it->second==job;
}
void Bridge::finishFile(unsigned id,const std::shared_ptr<FileJob>& job,net::Response result) {
    if(!currentFileJob(id,job))return;
    fileJobs.erase(id);
    response(id,std::move(result));
}
void Bridge::cancelFile(unsigned id) {
    if(auto it=fileJobs.find(id);it!=fileJobs.end()){
        auto job=it->second;
        job->cancel();
        if(job->kind==FileJob::Kind::Import&&!job->started.load()){
            if(auto selected=packages.find(job->token);selected!=packages.end()&&selected->second.importing==job)
                selected->second.importing.reset();
        }
        fileJobs.erase(it);
    }
}

void Bridge::chooseFile(unsigned id,PickerMode mode,std::string name,NativeFileChosen completion) {
    auto life=shared_from_this();
    auto job=fileJobs.at(id);
    if(!picker){finishFile(id,job,error(501,"file-picker-unavailable"));return;}
    emit({{"type","picking"},{"id",id}});
    auto weak=weak_from_this();
    auto post=schedule;
    auto done=std::make_shared<std::atomic<bool>>(false);
    try {
        // Even synchronous modal dialogs can re-enter window navigation.
        // Keep this bridge alive, but check the original job after return.
        picker(mode,std::move(name),[weak,post,id,job,done,completion=std::move(completion)](NativeFileChoice choice) mutable {
            if(done->exchange(true))return;
            post([weak,id,job,completion=std::move(completion),choice=std::move(choice)]() mutable {
                if(auto active=weak.lock();active&&active->currentFileJob(id,job))
                    completion(std::move(choice));
            });
        });
    }catch(...){if(!done->exchange(true))finishFile(id,job,error(503,"file-picker-failed"));}
}

// Build the same manifest used by the browser without sending model data
// through JS. Never descend into links, junctions or special files.
static void checkLocalPath(const std::filesystem::path& path) {
#ifdef _WIN32
    const auto attributes=GetFileAttributesW(path.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES || attributes&FILE_ATTRIBUTE_REPARSE_POINT)
        throw std::runtime_error("Unsupported file");
#else
    if(std::filesystem::is_symlink(path))throw std::runtime_error("Unsupported file");
#endif
}

static std::string modelFolderBody(const std::filesystem::path& root,size_t limit,const std::atomic<bool>& cancelled) {
    namespace fs=std::filesystem;
    checkLocalPath(root);
    Json files=Json::array();
    std::string body;
    unsigned entries=0;
    for(const auto& entry:fs::recursive_directory_iterator(root)){
        requireFileActive(cancelled);
        if(++entries>1024)throw FileTooLarge();
        checkLocalPath(entry.path());
        if(entry.is_directory())continue;
        if(!entry.is_regular_file() || files.size()>=casioemu::library::maxImportFiles)throw FileTooLarge();
        auto rel=entry.path().lexically_relative(root).generic_u8string();
        auto bytes=nativePathFile(entry.path(),false)->read(limit-body.size(),cancelled);
        files.push_back({std::string(rel.begin(),rel.end()),bytes.size()});
        body.append(bytes);
    }
    auto header=Json{{"folder",pathBasename(root)},{"files",std::move(files)}}.dump();
    if(header.size()>casioemu::library::maxImportManifestBytes || header.size()+1>limit-body.size())throw FileTooLarge();
    body.insert(0,header+"\n");
    return body;
}

void Bridge::pickLocal(unsigned id,PickerMode mode) {
    pending.insert(id);
    if(mode==PickerMode::ModelFolder && !backend.modelTransferEnabled()){
        response(id,error(403,"forbidden"));return;
    }
    if(!fileJobs.empty()){response(id,error(409,"busy"));return;}
    auto job=std::make_shared<FileJob>(FileJob::Kind::Pick);
    fileJobs.emplace(id,job);
    auto complete=[weak=weak_from_this(),id,job,mode](NativeFileChoice selected){
        auto self=weak.lock();
        if(!self||!self->currentFileJob(id,job))return;
        net::Response reply;
        if(!selected.file){
            reply.status=204;
            if(selected.failed)reply=error(503,"file-picker-failed");
        }else if(mode==PickerMode::ModelFolder){
            job->file=std::move(selected.file);
            self->readLocal(id,job,true,false);
            return;
        }else{
            static std::atomic<uint64_t> serial{0};
            self->textSource=std::move(selected.file);
            self->textToken="text-"+std::to_string(++serial);
            self->lastText.reset();
            reply.set_content(Json{{"token",self->textToken},{"name",self->textSource->name}}
                .dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
        }
        self->finishFile(id,job,std::move(reply));
    };
#ifndef __ANDROID__
    if(mode==PickerMode::RestoreText){
        if(!backend.enqueue([post=schedule,complete]{
            post([complete,choice=restoreDesktopText()]() mutable {complete(std::move(choice));});
        }))finishFile(id,job,error(503,"busy"));
        return;
    }
#endif
    chooseFile(id,mode,{},std::move(complete));
}

void Bridge::readLocal(unsigned id,const std::shared_ptr<FileJob>& job,bool folder,bool force) {
    auto& target=backend;
    emit({{"type","processing"},{"id",id}});
    if(!backend.enqueue([weak=weak_from_this(),post=schedule,&target,id,job,folder,previous=force?nullptr:lastText]{
        net::Response reply;
        std::shared_ptr<const std::string> content;
        try {
            requireFileActive(job->cancelled);
            if(folder){
                net::Request req;
                req.method="POST";req.path="/api/local/import-files";
                req.body=modelFolderBody(job->file->directory,net::requestBodyLimit(req.path),job->cancelled);
                requireFileActive(job->cancelled);
                reply=target.request(std::move(req));
            }else{
                auto bytes=job->file->read(256*1024,job->cancelled);
                if(previous && bytes==*previous)reply.status=204;
                else {
                    content=std::make_shared<const std::string>(std::move(bytes));
                    reply.set_content(*content,"text/plain");
                }
            }
        }catch(const FileTooLarge&){reply=error(413,"payload-too-large");}
        catch(const FileCancelled&){reply.status=204;}
        catch(...){reply=error(422,"file-read-failed");}
        post([weak,id,job,content,reply=std::move(reply)]() mutable {
            auto self=weak.lock();
            if(!self||!self->currentFileJob(id,job))return;
            if(content && job->file==self->textSource)self->lastText=content;
            self->finishFile(id,job,std::move(reply));
        });
    }))finishFile(id,job,error(503,"busy"));
}

void Bridge::pickPackage(unsigned id) {
    pending.insert(id);
    if(!backend.modelTransferEnabled()){response(id,error(403,"forbidden"));return;}
    // One package selection per document, exactly as the launcher supports.
    // Keep the previous one through a cancelled picker, replace it only on
    // successful selection. Do not accumulate whole archive caches.
    if(std::any_of(fileJobs.begin(),fileJobs.end(),[](const auto& item){return item.second->kind==FileJob::Kind::Pick||item.second->kind==FileJob::Kind::Import;}) ||
       std::any_of(packages.begin(),packages.end(),[](const auto& item){return bool(item.second.importing);})){
        response(id,error(503,"busy"));return;
    }
    auto job=std::make_shared<FileJob>(FileJob::Kind::Pick);
    fileJobs.emplace(id,job);
    chooseFile(id,PickerMode::Package,{},[weak=weak_from_this(),id,job](NativeFileChoice selected) {
        auto active=weak.lock();if(!active||!active->currentFileJob(id,job))return;
        if(!selected.file){
            net::Response reply;reply.status=204;
            active->finishFile(id,job,selected.failed?error(503,"file-picker-failed"):std::move(reply));return;
        }
        if(!selected.file->read){active->finishFile(id,job,error(503,"file-open-failed"));return;}
        job->file=std::move(selected.file);
        active->emit({{"type","processing"},{"id",id}});
        auto post=active->schedule;
        if(!active->backend.enqueue([weak,post,id,job] {
            std::shared_ptr<const std::string> body;
            net::Response reply;
            std::string name=job->file->name;
            try {
                const auto limit=net::requestBodyLimit("/api/local/import");
                auto bytes=job->file->read(limit,job->cancelled);
                if(bytes.size()>limit)throw FileTooLarge();
                requireFileActive(job->cancelled);
                body=std::make_shared<const std::string>(std::move(bytes));
            }catch(const FileTooLarge&){reply=error(413,"payload-too-large");}
            catch(const FileCancelled&){reply.status=204;}
            catch(...){reply=error(503,"file-open-failed");}
            post([weak,id,job,body=std::move(body),name=std::move(name),reply=std::move(reply)]() mutable {
                auto self=weak.lock();
                if(!self||!self->currentFileJob(id,job))return;
                if(body){
                    // Opaque globally unique handle, scoped to this document's
                    // map. A wrong password never reopens the selected file.
                    static std::atomic<uint64_t> sequence{0};
                    const auto token=std::to_string(++sequence);
                    const auto size=body->size();
                    const bool encrypted=packagePasswordHint(*body);
                    self->packages.clear();
                    self->packages.emplace(token,SelectedPackage{packageStem(name),std::move(body),{}});
                    reply.set_content(Json{{"token",token},{"name",name},{"size",size},{"encrypted",encrypted}}
                        .dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
                }
                self->finishFile(id,job,std::move(reply));
            });
        }))active->finishFile(id,job,error(503,"busy"));
    });
}

void Bridge::importSelectedPackage(unsigned id,const Json& msg) {
    pending.insert(id);
    if(!backend.modelTransferEnabled()){response(id,error(403,"forbidden"));return;}
    const auto token=msg.at("token").get<std::string>();
    const auto password=msg.value("password",std::string{});
    if(password.size()>2048){response(id,error(400,"invalid"));return;}
    auto selected=packages.find(token);
    if(selected==packages.end()){response(id,error(404,"file-not-found"));return;}
    if(selected->second.importing){response(id,error(409,"busy"));return;}
    auto job=std::make_shared<FileJob>(FileJob::Kind::Import);
    job->token=token;selected->second.importing=job;fileJobs.emplace(id,job);
    auto body=selected->second.bytes;
    auto name=selected->second.name;
    auto weak=weak_from_this();
    auto post=schedule;
    auto& target=backend;
    emit({{"type","processing"},{"id",id}});
    if(!backend.enqueue([weak,post,&target,id,token,job,body=std::move(body),name=std::move(name),password]() mutable {
        net::Response result;
        try {
            // Same management route, size guard, credential handling and
            // transactional importer as the ordinary browser HTTP request.
            requireFileActive(job->cancelled);
            net::Request req;
            req.method="POST";req.path="/api/local/import";
            req.headers.emplace("content-type","application/octet-stream");
            req.headers.emplace("x-casioemu-package-name",std::move(name));
            req.headers.emplace("x-casioemu-package-password",password);
            req.body=*body;
            job->started=true;
            requireFileActive(job->cancelled);
            result=target.request(std::move(req));
        }catch(const FileCancelled&){result.status=204;}
        catch(...){result=error(500,"internal");}
        bool retry=false;
        if(result.status==422){
            auto detail=Json::parse(result.body,nullptr,false);
            if(detail.is_object()){
                auto code=detail.value("error",std::string{});
                retry=code=="password-required"||code=="password-invalid";
            }
        }
        post([weak,id,token,job,retry,result=std::move(result)]() mutable {
            if(auto self=weak.lock();self&&!self->closed){
                if(auto it=self->packages.find(token);it!=self->packages.end()&&it->second.importing==job){
                    if(retry||result.status==204)it->second.importing.reset();
                    else self->packages.erase(it);
                }
                self->finishFile(id,job,std::move(result));
            }
        });
    })){
        selected->second.importing.reset();
        finishFile(id,job,error(503,"busy"));
    }
}

void Bridge::exportSelectedFile(unsigned id,const Json& msg) {
    pending.insert(id);
    const auto kind=msg.value("kind",std::string("package"));
    const bool diagnostics=kind=="diagnostics";
    if(kind!="package"&&!diagnostics){response(id,error(400,"invalid"));return;}
    if(!diagnostics&&!backend.modelTransferEnabled()){response(id,error(403,"forbidden"));return;}
    if(!picker){response(id,error(501,"file-picker-unavailable"));return;}
    auto model=diagnostics?std::string{}:msg.at("model").get<std::string>();
    auto name=diagnostics?std::string("CasioEmu-diagnostics.txt"):suggestedFileName(msg.at("name").get<std::string>());
    auto password=diagnostics?std::string{}:msg.value("password",std::string{});
    if((!diagnostics&&!instanceId(model))||name.size()>1024||password.size()>2048){response(id,error(400,"invalid"));return;}
    auto job=std::make_shared<FileJob>(FileJob::Kind::Export);
    fileJobs.emplace(id,job);
    auto weak=weak_from_this();
    auto post=schedule;
    auto& target=backend;
    emit({{"type","processing"},{"id",id}});
    // Generate the complete package before asking where to save it. Invalid
    // exports never open/truncate a selected destination.
    if(!backend.enqueue([weak,post,&target,id,job,diagnostics,model=std::move(model),name=std::move(name),password=std::move(password)]() mutable {
        net::Response result;
        try {
            requireFileActive(job->cancelled);
            net::Request req;
            if(diagnostics){
                req.method="GET";req.path="/api/settings/logs/export";
            }else{
                req.method="POST";req.path="/api/local/export/"+model;
                req.headers.emplace("x-casioemu-package-password",std::move(password));
            }
            result=target.request(std::move(req));
            if(result.status==200&&(result.file||!result.staticBody.empty())){
                result.body=responseBytes(result);
                result.file.reset();result.staticBody={};
            }
        }catch(const FileCancelled&){result.status=204;}
        catch(...){result=error(500,"internal");}
        post([weak,id,job,name=std::move(name),result=std::move(result)]() mutable {
            auto self=weak.lock();
            if(!self||!self->currentFileJob(id,job))return;
            if(result.status!=200){self->finishFile(id,job,std::move(result));return;}
            auto bytes=std::make_shared<const std::string>(std::move(result.body));
            self->chooseFile(id,PickerMode::Save,std::move(name),[weak,id,job,bytes=std::move(bytes)](NativeFileChoice selected) {
                auto active=weak.lock();if(!active||!active->currentFileJob(id,job))return;
                if(!selected.file){
                    net::Response reply;reply.status=204;
                    active->finishFile(id,job,selected.failed?error(503,"file-picker-failed"):std::move(reply));return;
                }
                if(!selected.file->write){active->finishFile(id,job,error(503,"file-write-failed"));return;}
                job->file=std::move(selected.file);
                active->emit({{"type","processing"},{"id",id}});
                auto post=active->schedule;
                if(!active->backend.enqueue([weak,post,id,job,bytes] {
                    net::Response reply;
                    try {
                        job->file->write(*bytes,job->cancelled);
                        reply.set_content(R"({"saved":true})","application/json");
                    }catch(const FileCancelled&){reply.status=204;}
                    catch(...){reply=error(503,"file-write-failed");}
                    post([weak,id,job,reply=std::move(reply)]() mutable {
                        if(auto self=weak.lock();self&&!self->closed)self->finishFile(id,job,std::move(reply));
                    });
                }))active->finishFile(id,job,error(503,"busy"));
            });
        });
    }))finishFile(id,job,error(503,"busy"));
}

void Bridge::schedulePump() {
    if (queued.exchange(true)) return;
    schedule([weak=weak_from_this()] {
        if (auto active=weak.lock()) {
            active->queued=false;
            active->pump();
        }
    });
}
void Bridge::pump() {
    if (closed || !session.next || !credit) return;
    auto packet=session.next();
    if (!packet) return;
    if (packet->empty()) {detach(true);return;}
    credit=false;
    if (mapped && shared && packet->size()<=server::wire::maxPacketBytes) {
        std::copy(packet->begin(),packet->end(),shared.get());
        emit({{"type","packet"},{"id",channel},{"length",packet->size()}});
    } else if (binary) {
        pendingPacket=std::move(packet);
        emit({{"type","packet"},{"id",channel},{"binary",true},{"length",pendingPacket->size()}});
    } else emit({{"type","packet"},{"id",channel},{"payload",toBase64(*packet)}});
}
void Bridge::detach(bool notify) {
    if (session.disconnect) session.disconnect();
    session={};
    mapped=false;
    binary=false;
    pendingPacket.reset();
    shared.reset();
    credit=false;
    if (notify) emit({{"type","closed"},{"id",channel}});
    channel=0;
}
void Bridge::close() {
    if (closed) return;
    closed=true;
    detach(false);
    uploads.clear();
    downloads.clear();
    for(auto& [_,job]:fileJobs)job->cancel();
    fileJobs.clear();
    packages.clear();
    textSource.reset();
    lastText.reset();
    pending.clear();
}

void Bridge::message(std::string_view json) {
    if (closed || json.size()>4*((server::wire::maxPacketBytes+2)/3)+16384) return;
    auto msg=Json::parse(json,nullptr,false);
    if (!msg.is_object() || !msg.contains("type") || !msg.at("type").is_string() ||
        !msg.contains("id") || !msg.at("id").is_number_unsigned() || msg.at("id")>UINT32_MAX) return;
    const unsigned id=msg.at("id");
    const auto& type=msg.at("type");
    const bool management=type=="request" || type=="authorize" || type=="file-folder" ||
        type=="file-remember" ||
        type=="file-text" || type=="file-read" || type=="file-pick" ||
        type=="file-import" || type=="file-export" || type=="file-release";
    try {
        if (management) {
            if (pending.contains(id) || uploads.contains(id) || downloads.contains(id)) return;
            if (type!="file-release" && pending.size()+uploads.size()+downloads.size()>=maxInflight) {
                logger::Warn("IPC","Request %u rejected (in-flight limit)",id);
                emit({{"type","reply"},{"id",id},{"status",503},{"length",0}});
                return;
            }
        }
        if (type=="request") request(id,msg);
        else if(type=="file-folder")pickLocal(id,PickerMode::ModelFolder);
        else if(type=="file-text" && msg.value("restore",false))pickLocal(id,PickerMode::RestoreText);
        else if(type=="file-remember"){
            const bool enabled=msg.at("enabled").get<bool>();
            pending.insert(id);
            if(!textSource || !textSource->remember || msg.at("token")!=textToken){
                response(id,error(404,"file-not-found"));return;
            }
            if(!fileJobs.empty()){response(id,error(409,"busy"));return;}
            auto job=std::make_shared<FileJob>(FileJob::Kind::Read);
            job->file=textSource;
            fileJobs.emplace(id,job);
            if(!backend.enqueue([weak=weak_from_this(),post=schedule,id,job,enabled]{
                net::Response reply;
                reply.status=204;
                if(!job->cancelled && !job->file->remember(enabled))reply=error(403,"file-grant-failed");
                post([weak,id,job,reply=std::move(reply)]() mutable {
                    if(auto self=weak.lock())self->finishFile(id,job,std::move(reply));
                });
            }))finishFile(id,job,error(503,"busy"));
        }
        else if(type=="file-text")pickLocal(id,PickerMode::Text);
        else if(type=="file-read"){
            pending.insert(id);
            if(!textSource || msg.at("token")!=textToken){response(id,error(404,"file-not-found"));return;}
            auto job=std::make_shared<FileJob>(FileJob::Kind::Read);
            job->file=textSource;
            fileJobs.emplace(id,job);
            readLocal(id,job,false,msg.value("force",false));
        }
        else if(type=="file-pick")pickPackage(id);
        else if(type=="file-import")importSelectedPackage(id,msg);
        else if(type=="file-export")exportSelectedFile(id,msg);
        else if(type=="file-release"){
            pending.insert(id);
            if(textSource && msg.at("token")==textToken){textSource.reset();lastText.reset();textToken.clear();}
            if(auto it=packages.find(msg.at("token").get<std::string>());it!=packages.end()){
                if(it->second.importing)it->second.importing->cancel();
                packages.erase(it);
            }
            net::Response reply;reply.status=204;response(id,std::move(reply));
        }
        else if (type=="upload") {
            auto it=uploads.find(id);
            if (it==uploads.end()) return;
            auto& upload=it->second;
            auto& dst=upload.request.body;
            auto data=fromBase64(msg.at("payload").get_ref<const std::string&>(),upload.blockSize);
            if (data.empty() || data.size()!=std::min(upload.blockSize,upload.length-dst.size())) throw std::invalid_argument("Invalid chunk");
            dst+=data;
            if (dst.size()==upload.length) {
                auto req=std::move(upload.request);
                uploads.erase(it);
                pending.insert(id);
                submit(id,std::move(req));
            } else emit({{"type","ack"},{"id",id}});
        } else if (type=="pull") {
            auto it=downloads.find(id);
            if (it==downloads.end()) return;
            auto& body=it->second;
            auto payload=toBase64(std::string_view(body.data).substr(body.offset,block));
            body.offset+=std::min(block,body.data.size()-body.offset);
            if (body.offset==body.data.size()) downloads.erase(it);
            emit({{"type","chunk"},{"id",id},{"payload",std::move(payload)}});
        } else if (type=="cancel") {
            uploads.erase(id);
            downloads.erase(id);
            cancelFile(id);
            pending.erase(id);
        } else if (type=="open") {
            detach(false);
            channel=id;
            auto target=msg.at("instance").get<std::string>();
            if (instanceId(target))
                session=backend.connect(std::move(target),[weak=weak_from_this()]{if (auto active=weak.lock()) active->schedulePump();});
            if (!session.next) {detach(true);return;}
            if (share && msg.value("shared",false)) shared=share(channel,server::wire::maxPacketBytes);
            binary=msg.value("binary",false);
            emit({{"type","opened"},{"id",channel}});
            credit=true;
            schedulePump();
        } else if (type=="close" && id==channel) detach(false);
        else if (type=="mapped" && id==channel && shared) mapped=true;
        else if (type=="credit" && id==channel) {
            pendingPacket.reset();
            credit=true;
            schedulePump();
        } else if (type=="fallback" && id==channel && pendingPacket) {
            binary=false;
            auto packet=std::move(pendingPacket);
            emit({{"type","packet"},{"id",channel},{"payload",toBase64(*packet)}});
        }
        else if (type=="send" && id==channel && session.message) {
            auto packet=fromBase64(msg.at("payload").get_ref<const std::string&>(),server::wire::maxPacketBytes);
            if (!session.message(packet)) detach(true);
        } else if (type=="authorize") {
            auto url=msg.at("url").get<std::string>();
            pending.insert(id);
            auto weak=weak_from_this();
            auto& target=backend;
            if (!backend.enqueue([weak,post=schedule,&target,id,url=std::move(url)] {
                const auto allowed=target.canOpenVerification(url);
                post([weak,id,url,allowed] {
                    if (auto active=weak.lock();active && active->pending.contains(id)) {
                        if (allowed && active->openExternal(url)) {
                            net::Response res; res.status=204;
                            active->response(id,std::move(res));
                        } else {
                            if (allowed) active->backend.cancelAuthorization();
                            active->response(id,error(400,"browser-open-failed"));
                        }
                    }
                });
            })) response(id,error(503,"busy"));
        }
    } catch (...) {
        logger::Warn("IPC","Invalid bridge message (request %u)",id);
        if (type=="open" || type=="send") detach(true);
        else if (management || type=="upload") {
            cancelFile(id);
            uploads.erase(id);
            pending.insert(id);
            response(id,error(400,"invalid"));
        }
    }
}

void Bridge::resource(std::string uri,Resource receive) {
    auto& target=backend;
    auto result=std::make_shared<Resource>(std::move(receive));
    if (uri.size()>4096 || !backend.enqueue([post=schedule,&target,result,uri=std::move(uri)] {
        net::Response res;
        try {
            res=target.resource(asset(uri));
            if (auto ct=res.headers.find("Content-Type");ct!=res.headers.end() && ct->second.starts_with("text/html"))
                res.set_header("Content-Security-Policy","frame-src 'none'; object-src 'none'");
            res.body=responseBytes(res);
            res.file.reset();
            res.staticBody={};
        } catch (...) {res=error(500,"internal");}
        if(res.status>=400)logger::Warn("WebView","Local resource failed (status %d)",res.status);
        post([result,res=std::move(res)]() mutable {(*result)(std::move(res));});
    })) {
        logger::Warn("WebView","Local resource rejected (URI too long or queue full)");
        (*result)(error(503,"busy"));
    }
}
}
