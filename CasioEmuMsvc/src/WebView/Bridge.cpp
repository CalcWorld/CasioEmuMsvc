#include "Platform/Diagnostics.hpp"
#define NOMINMAX
#include "Bridge.hpp"
#include "../Desktop/ModelShortcut.hpp"
#include "../Server/Protocol.hpp"
#ifdef __ANDROID__
#include "Platform/AndroidPlatform.hpp"
#endif
#include <array>
#include <algorithm>
#include <csignal>

namespace casioemu::desktop {
namespace {
constexpr std::string_view alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string toBase64(std::string_view bytes) {
    std::string out;
    out.reserve((bytes.size()+2)/3*4);
    for (size_t at=0;at<bytes.size();at+=3) {
        const unsigned a=static_cast<unsigned char>(bytes[at]);
        const unsigned b=at+1<bytes.size()?static_cast<unsigned char>(bytes[at+1]):0;
        const unsigned c=at+2<bytes.size()?static_cast<unsigned char>(bytes[at+2]):0;
        out+=alphabet[a>>2];
        out+=alphabet[((a&3)<<4)|(b>>4)];
        out+=at+1<bytes.size()?alphabet[((b&15)<<2)|(c>>6)]:'=';
        out+=at+2<bytes.size()?alphabet[c&63]:'=';
    }
    return out;
}

std::string fromBase64(std::string_view text,size_t max) {
    if (text.size()%4 || text.size()>(max+2)/3*4) throw std::invalid_argument("Invalid payload");
    std::string out;
    out.reserve(text.size()/4*3);
    static constexpr auto lookup=[] {
        std::array<unsigned char,256> table{};
        table.fill(255);
        for (unsigned char i=0;i<alphabet.size();++i) table[alphabet[i]]=i;
        return table;
    }();
    auto get=[](char c) {
        auto n=lookup[static_cast<unsigned char>(c)];
        if (n==255) throw std::invalid_argument("Invalid payload");
        return static_cast<unsigned>(n);
    };
    for (size_t i=0;i<text.size();i+=4) {
        const auto a=get(text[i]), b=get(text[i+1]);
        out+=char((a<<2)|(b>>4));
        if (text[i+2]=='=') {
            if (text[i+3]!='=' || i+4!=text.size() || (b&15)) throw std::invalid_argument("Invalid payload");
            break;
        }
        const auto c=get(text[i+2]);
        out+=char((b<<4)|(c>>2));
        if (text[i+3]=='=') {
            if (i+4!=text.size() || (c&3)) throw std::invalid_argument("Invalid payload");
            break;
        }
        out+=char((c<<6)|get(text[i+3]));
    }
    if (out.size()>max) throw std::invalid_argument("Payload too large");
    return out;
}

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
        return android::CreateShortcut(folder,data["name"],data["icon"]) ? reply : error(400,"shortcut-failed");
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
    auto length=value.body.size();
    if (length) downloads.emplace(id,Download{std::move(value.body)});
    emit({{"type","reply"},{"id",id},{"status",value.status},{"headers",value.headers},{"length",length}});
}
void Bridge::submit(unsigned id,net::Request req) {
    auto weak=weak_from_this();
    auto post=schedule;
    auto& target=backend;
    if (!backend.enqueue([weak,post,&target,id,req=std::move(req)]() mutable {
        net::Response result;
        try {
            if (req.method=="GET" && req.path.substr(0,req.path.find('?')).ends_with("/panel"))
                result=target.resource(asset(req.path));
            else result=target.request(std::move(req));
            if (result.file || !result.staticBody.empty()) result.body=responseBytes(result);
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
    pending.clear();
}

void Bridge::message(std::string_view json) {
    if (closed || json.size()>4*((server::wire::maxPacketBytes+2)/3)+16384) return;
    auto msg=Json::parse(json,nullptr,false);
    if (!msg.is_object() || !msg.contains("type") || !msg.at("type").is_string() ||
        !msg.contains("id") || !msg.at("id").is_number_unsigned() || msg.at("id")>UINT32_MAX) return;
    const unsigned id=msg.at("id");
    const auto& type=msg.at("type");
    try {
        if (type=="request" || type=="authorize") {
            if (pending.contains(id) || uploads.contains(id) || downloads.contains(id)) return;
            if (pending.size()+uploads.size()+downloads.size()>=maxInflight) {
                emit({{"type","reply"},{"id",id},{"status",503},{"length",0}});
                return;
            }
        }
        if (type=="request") request(id,msg);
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
        if (type=="open" || type=="send") detach(true);
        else if (type=="request" || type=="upload" || type=="authorize") {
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
        post([result,res=std::move(res)]() mutable {(*result)(std::move(res));});
    })) (*result)(error(503,"busy"));
}
}
