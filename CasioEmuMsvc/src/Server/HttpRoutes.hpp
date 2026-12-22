#pragma once
#include "LocalModels.hpp"
#include "Plugins.hpp"
#include "InstanceManager.hpp"
#include "PanelResource.hpp"
#include "FrontendAssets.hpp"
#include "Ext/3rd_licenses.h"
#include "git_info.h"
#include <regex>
#include <future>
#ifdef CASIOEMU_SERVER_ONLINE
#include "OnlineModels.hpp"
#include "StartupUi/UpdateChecker.h"
#endif

namespace casioemu::server {
class HttpRoutes {
	using Request=net::Request;
	using Response=net::Response;
	struct Route {
		std::string method;
		std::regex path;
		std::function<void(const Request&,Response&)> handle;
	};
	std::vector<Route> routes;
	fs::path webroot;
	void route(std::string method,const char* pattern,std::function<void(const Request&,Response&)> handle) {
		routes.push_back({std::move(method),std::regex(pattern),std::move(handle)});
	}
	Catalog& catalog;
	LocalModels& local;
	InstanceManager& instances;
	const std::string localHost, localhostAlias;
	Plugins plugins;
	const unsigned generation;
    const unsigned mainPort;
    const bool desktopMode;
    struct PluginListener {
        std::atomic<bool> stopping{false};
        std::thread thread;
        ~PluginListener() {
            stopping=true;
            if (thread.joinable()) thread.join();
        }
    };
    std::mutex listenerMutex;
    std::map<std::string,std::unique_ptr<PluginListener>> listeners;
	const bool modelTransfer;

	void pluginRoutes() {
		route("GET","/api/plugins",[this](const Request& req,Response& res) {
			auto items=plugins.list();
			catalog.pluginFailures(items,localClient(req));
			reply(res,items);
		});
		route("PUT","/api/plugins/([A-Za-z0-9_-]+)",[this](const Request& req,Response& res) {
			res.status=req.body.size()<=16384 && plugins.save(req.parameter,Json::parse(req.body,nullptr,false))?204:400;
		});
        route("POST","/api/plugins/([A-Za-z0-9_-]+)/restart",[this](const Request& req,Response& res) {
            std::lock_guard lock(listenerMutex);
            // Stop accepting on the old listener, and let its in-flight ABI
            // invocations finish before reloading this particular module.
            listeners.erase(req.parameter);
            if (!plugins.reloadService(req.parameter)) { res.status=400;return; }
            res.status=startListener(req.parameter)?204:503;
        });
    }

    Response pluginEndpoint(const Request& req,const std::string& endpoint,unsigned port) {
        Response res;
        res.set_header("Cache-Control","no-store");
        if (!plugins.endpoint(endpoint,port)) {res.status=404;return res;}
        if (req.method=="GET" || req.method=="HEAD") {
            res.status=405;
            res.set_header("Allow","POST");
            return res;
        }
        if (req.method!="POST") {res.status=404;return res;}
        if (req.body.size()>65536) {res.status=413;return res;}
        try {
            // Preserve access to online instances only for a direct local
            // client on this listener (not for traffic arriving via a proxy).
            const bool includeOnline=directHost(req,port) &&
                (!req.headers.contains("origin") || req.get_header_value("Origin")=="http://"+req.get_header_value("Host"));
            auto result=plugins.post(endpoint,port,req.body,[this,includeOnline](const auto& method,const auto& args,const CE_Stream* io){
                return instances.pluginRequest(method,args,io,includeOnline);
            });
            res.status=result.at("status");
            if (result.contains("body")) reply(res,result.at("body"));
        } catch (...) {exception(req,res,std::current_exception());}
        return res;
    }

    bool startListener(const std::string& id) {
        for (auto endpoint:plugins.endpoints()) {
            if (endpoint.id!=id || !endpoint.port) continue;
            if (!desktopMode && endpoint.port==mainPort) {
                plugins.listenerFailure(id,"Plugin port is already used by the main service: "+std::to_string(endpoint.port));
                return false;
            }
            auto listener=std::make_unique<PluginListener>();
            auto* running=listener.get();
            std::promise<std::string> started;
            auto ready=started.get_future();
            try {
                running->thread=std::thread([this,running,endpoint,started=std::move(started)]() mutable {
                bool bound=false;
                try {
                    net::Service service;
                    service.port=endpoint.port;
                    service.httpBodyLimit=65536;
                    service.http=[this,&endpoint](const Request& req) {
                        if (req.path=="/"+endpoint.path) return pluginEndpoint(req,endpoint.path,endpoint.port);
                        Response result; result.status=404; return result;
                    };
                    service.onListen=[&] {bound=true;started.set_value({});};
                    service.run(running->stopping);
                } catch (const std::exception& e) {
                    if (!bound) started.set_value(e.what());
                } catch (...) {
                    if (!bound) started.set_value("Plugin listener failed");
                }
                });
            } catch (const std::exception& e) {
                plugins.listenerFailure(id,e.what());
                return false;
            }
            auto error=ready.get();
            if (!error.empty()) {
                plugins.listenerFailure(id,std::move(error));
                return false;
            }
            listeners[id]=std::move(listener);
        }
        return true;
    }
#ifdef CASIOEMU_SERVER_ONLINE
	OnlineModels online;
	UpdateChecker updateChecker;
#endif

	bool directHost(const Request& req,unsigned port=0) const {
        const auto host=req.get_header_value("Host");
        const bool hostMatches=port?(host=="127.0.0.1:"+std::to_string(port) || host=="localhost:"+std::to_string(port))
            :(host==localHost || host==localhostAlias);
        return req.remote_addr=="127.0.0.1" && hostMatches &&
			!req.headers.contains("forwarded") && !req.headers.contains("x-forwarded-host") &&
			!req.headers.contains("x-forwarded-for") && !req.headers.contains("x-forwarded-proto") &&
			!req.headers.contains("x-real-ip") && !req.headers.contains("cf-connecting-ip");
	}
	bool directOrigin(const Request& req) const {
		return directHost(req) && req.get_header_value("Origin")=="http://"+req.get_header_value("Host");
	}

	bool localClient(const Request& req) const { return req.desktop || directHost(req); }
	bool localAction(const Request& req) const { return req.desktop || directOrigin(req); }

	static void reply(Response& res,const Json& value) {
		res.set_header("Cache-Control","no-store");
		res.set_content(value.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
	}

	static int status(Failure kind) {
		switch(kind) {
		case Failure::invalid: return 400;
		case Failure::missing: return 404;
		case Failure::conflict: return 409;
		case Failure::rejected: return 422;
		case Failure::unauthorized: return 401;
		case Failure::unavailable: return 503;
		case Failure::upstream: return 502;
		default: return 500;
		}
	}

	static void exception(const Request&,Response& res,std::exception_ptr error) {
		try { std::rethrow_exception(error); }
		catch (const ServiceError& e) {
			res.status=status(e.kind);
			Json result={{"error",e.what()}};
			if (!e.field.empty()) result["field"]=e.field;
			if (!e.detail.empty()) result["detail"]=e.detail;
			reply(res,result);
		} catch (...) { res.status=500; reply(res,{{"error","internal"}}); }
	}

	static void emptyError(const Request& req,Response& res) {
		if (!req.path.starts_with("/api/") || !res.body.empty()) return;
		const char* code="request-failed";
		switch(res.status) {
		case 400: code="invalid"; break;
		case 403: code="forbidden"; break;
		case 404: code="not-found"; break;
		case 413: code="payload-too-large"; break;
		case 500: code="internal"; break;
		}
		reply(res,{{"error",code}});
	}

#ifdef CASIOEMU_SERVER_ONLINE
	void onlineRoutes() {
		route("GET","/api/online/status", [this](const Request& req,Response& res) {
			if (!localClient(req)) {res.status=403;return;}
			reply(res,online.status());
		});
		route("GET","/api/online/models", [this](const Request& req,Response& res) {
			if (!localClient(req)) {res.status=403;return;}
			reply(res,online.list());
		});
		route("POST","/api/online/([a-z]+)", [this](const Request& req,Response& res) {
			if (!req.desktop && (!directOrigin(req) || req.get_header_value("X-CasioEmu-Local-Manager")!="1")) {res.status=403;return;}
            if (req.desktop && req.parameter=="cancel") { online.cancelDesktop(); res.status=204; return; }
			auto result=online.command(req.parameter,req.body);
			if (result.is_null()) res.status=204;
			else reply(res,result);
		});
		route("GET","/online-approval/([0-9]+)", [this](const Request& req,Response& res) {
			if (desktopMode || !directHost(req) || req.get_header_value("Host")!=localHost) {res.status=403;return;}
			online.approve(req.parameter,req.grant);
			res.set_header("Cache-Control","no-store");
			res.set_redirect("/");
		});
		route("GET","/api/startup/update", [this](const Request&, Response& res) {
			updateChecker.Start();
			if(!updateChecker.Ready()) {res.set_header("Cache-Control","no-store");res.status=202;return;}
			const auto result=updateChecker.TakeResult(false);
			if(result.tag.empty()) {res.set_header("Cache-Control","no-store");res.status=204;return;}
			reply(res,{{"tag",result.tag},{"url",result.url},{"title",result.title},{"notes",result.notes}});
		});
	}
#endif

	void modelRoutes() {
		route("GET","/api/local/models", [this](const Request& req,Response& res) {
			auto listing=catalog.list();
			listing["modelTransfer"]=modelTransfer;
#ifdef CASIOEMU_SERVER_ONLINE
			listing["onlineModels"]=localClient(req);
#endif
			reply(res,listing);
		});
		route("POST","/api/local/refresh", [this](const Request&,Response& res) {
			local.scan();
			res.status=204;
		});
		route("POST","/api/local/import", [this](const Request& req,Response& res) {
			if (!modelTransfer) {res.status=403;return;}
			if (req.body.empty() || req.body.size()>16*1024*1024) {res.status=413;return;}
			local.importModel(req.body,req.get_header_value("X-CasioEmu-Package-Name"),
				req.get_header_value("X-CasioEmu-Package-Password"));
			res.status=201;
		});
		route("POST","/api/local/export/([0-9]+)", [this](const Request& req,Response& res) {
			if (!modelTransfer) {res.status=403;return;}
			res.set_header("Cache-Control","no-store");
			res.set_content(local.exportModel(req.parameter,req.get_header_value("X-CasioEmu-Package-Password")),
				"application/octet-stream");
		});
		route("GET","/api/local/editor/([0-9]{1,20})", [this](const Request& req,Response& res) {
			reply(res,local.editor(req.parameter));
		});
		route("PUT","/api/local/editor/([0-9]{1,20})", [this](const Request& req,Response& res) {
			if (req.body.empty() || req.body.size()>4*1024*1024) {res.status=413;return;}
			auto change=Json::parse(req.body,nullptr,false);
			if (change.is_discarded()) {res.status=400;return;}
			reply(res,local.save(req.parameter,change));
		});
		route("GET","/api/local/models/([0-9]+)/panel", [this](const Request& req,Response& res) {
			localPanel(local.panel(req.parameter,req.version),req,res);
		});
	}

	void instanceRoutes() {
		route("GET","/api/service",[this](const Request&,Response& res) {
			reply(res,{{"generation",generation}});
		});
		route("POST","/api/service/restart",[this](const Request&,Response& res) {
			reply(res,{{"generation",generation}});
			res.status=202;
			res.restart=true;
		});
		route("POST","/api/instances/([0-9]+)/restart",[this](const Request& req,Response& res) {
			auto entry=catalog.find(req.parameter);
			if (!entry) {res.status=404;return;}
			if (entry->folder.empty() && !localAction(req)) {res.status=403;return;}
			auto current=entry->get();
			if (!current) {res.status=409;return;}
			auto next=entry->start(instances.executable,instances.slots,nullptr,current);
			if (!next) {res.status=409;return;}
			res.status=InstanceManager::ready(next,true)?204:503;
		});
		route("GET","/api/instances", [this](const Request& req,Response& res) {
			reply(res,catalog.instances(localClient(req)));
		});
		route("POST","/api/local/launch", [this](const Request& req, Response& res) {
			if (req.body.empty() || req.body.size()>20 || req.body.find_first_not_of("0123456789")!=std::string::npos) {res.status=400;return;}
			instances.launchLocal(req.body);
			res.status=204;
		});
		route("DELETE","/api/instances/([0-9]+)", [this](const Request& req, Response& res) {
			auto entry = catalog.find(req.parameter);
			if (!entry) { res.status = 404; return; }
			if (entry->folder.empty() && !localAction(req)) {res.status=403;return;}
			res.status=instances.stop(entry)?204:202;
		});
		route("GET","/api/instances/([0-9]+)/panel", [this](const Request& req, Response& res) {
			auto entry = catalog.find(req.parameter);
			if (!entry) { res.status = 404; return; }
#ifdef CASIOEMU_SERVER_ONLINE
			if (entry->folder.empty()) {
				if (!localClient(req)) {res.status=403;return;}
				servePanel(req,res,entry->renderedPanel,entry->panelMime,entry->info.at("panelRevision").get<std::string>());
				return;
			}
#endif
			auto [active,_]=Catalog::active(entry);
			localPanel(active?active->panel:local.panel(req.parameter,req.version),req,res);
		});
	}

	void staticFile(const Request& req,Response& res) const {
		res.status=404;
		if(req.path.empty() || req.path.front()!='/' || req.path.size()>2048) return;
		auto path=req.path.substr(1);
		if(path.empty() || path=="emu" || path=="emu/" || path=="debugger" || path=="debugger/") path="index.html";
		// Only serve real files below the public directory. Reject Windows
		// drive names, UNC paths, alternate streams and path traversal.
		if(path.find_first_of("\\:%")!=std::string::npos || path.starts_with('/') ||
			path.find("..")!=std::string::npos || path.find('\0')!=std::string::npos) return;
		static const std::map<std::string,std::string> mime={
			{".html","text/html; charset=utf-8"},{".js","text/javascript"},{".mjs","text/javascript"},
			{".css","text/css"},{".json","application/json"},{".png","image/png"},{".svg","image/svg+xml"},
			{".ico","image/x-icon"},{".jpg","image/jpeg"},{".webp","image/webp"},{".wasm","application/wasm"},
			{".woff","font/woff"},{".woff2","font/woff2"},{".ttf","font/ttf"},{".txt","text/plain"}
		};
		static const std::regex hashedAsset(R"(^assets/[^/]+-[A-Za-z0-9_-]{8}\.[A-Za-z0-9]+$)");
		const bool immutable=std::regex_match(path,hashedAsset);
		const auto dot=path.find_last_of('.');
		const auto type=dot==path.npos?mime.end():mime.find(path.substr(dot));
		const auto contentType=type==mime.end()?"application/octet-stream":type->second;
		if (webroot.empty()) {
#ifdef CASIOEMU_EMBED_FRONTEND
			serveEmbedded(req,res,path,immutable);
			if (res.status==200) res.set_header("Content-Type",contentType);
#endif
			return;
		}
		std::error_code error;
		auto file=fs::canonical(webroot/path,error);
		if(error || !fs::is_regular_file(file,error)) return;
		const auto relative=file.lexically_relative(webroot);
		if(relative.empty() || *relative.begin()=="..") return;
		auto in=std::make_shared<std::ifstream>(file,std::ios::binary|std::ios::ate);
		const auto end=in->tellg();
		if(end<0 || static_cast<uintmax_t>(end)>SIZE_MAX) return;
		in->seekg(0);
		const auto revision=fileHash(*in);
		if (revision.empty()) return;
		res.file=std::move(in);
		res.fileSize=static_cast<size_t>(end);
		res.status=200;
		cacheResource(req,res,revision,immutable);
		res.set_header("Content-Type",contentType);
	}

public:
	HttpRoutes(LocalModels& models,InstanceManager& manager,unsigned port,unsigned generation,bool modelTransfer,bool desktop)
		: catalog(manager.catalog), local(models), instances(manager),
		  localHost("127.0.0.1:"+std::to_string(port)), localhostAlias("localhost:"+std::to_string(port)),
		  plugins(manager.executable,"service",[this](const auto& method,const auto& args,const CE_Stream* io){return instances.pluginRequest(method,args,io);}),generation(generation),mainPort(port),desktopMode(desktop),modelTransfer(modelTransfer)
#ifdef CASIOEMU_SERVER_ONLINE
		  ,online(manager,localHost,desktop)
#endif
	{}

    void cancelAuthorization() {
#ifdef CASIOEMU_SERVER_ONLINE
        if (desktopMode) online.cancelDesktop();
#endif
    }
    bool canOpenVerification(std::string_view url) {
#ifdef CASIOEMU_SERVER_ONLINE
        return desktopMode && online.canOpenVerification(url);
#else
        return false;
#endif
    }

    void startListeners() {
        std::lock_guard lock(listenerMutex);
        plugins.startService();
        for (const auto& endpoint:plugins.endpoints()) startListener(endpoint.id);
    }
    void stopListeners() {
        std::lock_guard lock(listenerMutex);
        listeners.clear();
    }

	net::Session connect(const Request& req,net::Wake wake) {
		auto entry=catalog.find(req.id);
		if(entry && (!entry->folder.empty() || localAction(req)))
			if(auto instance=entry->get()) return instance->client(std::move(wake));
		return {};
	}

	Response resource(Request& req) {
		Response res;
		res.status=404;
		if ((req.method!="GET" && req.method!="HEAD") || req.path.size()>2048) return res;
		// Virtual-resource adapters may load only published model images and
		// frontend files, not invoke the full management API.
		if (req.path.starts_with("/api/")) {
			static const std::regex panel(R"(^/api/(instances|local/models)/[0-9]+/panel$)");
			if (std::regex_match(req.path,panel)) return dispatch(req);
		} else staticFile(req,res);
		return res;
	}

	Response dispatch(Request& req) {
		Response res;
		res.set_header("Cache-Control","no-store");
		try {
			if(req.path.size()>2048) {res.status=400;emptyError(req,res);return res;}
			const auto method=req.method=="HEAD"?"GET":req.method;
			std::smatch match;
			for(const auto& route:routes) {
				if(method!=route.method || !std::regex_match(req.path,match,route.path)) continue;
				if(match.size()>1) req.parameter=match[1].str();
				route.handle(req,res);
				if(res.status>=400) emptyError(req,res);
				return res;
			}
            if (!desktopMode && !req.desktop && req.path.starts_with('/') && req.path.size()>1) {
                auto endpoint=req.path.substr(1);
                if (plugins.endpoint(endpoint,0)) return pluginEndpoint(req,endpoint,0);
            }
			res.status=404;
			if(method=="GET" && !req.path.starts_with("/api/")) staticFile(req,res);
			if(res.status>=400) emptyError(req,res);
		} catch(...) {exception(req,res,std::current_exception());}
		return res;
	}

	void configure(const fs::path& root) {
		if (!root.empty()) {
			webroot=fs::canonical(root);
			if(!fs::is_directory(webroot)) throw std::runtime_error("Invalid webroot");
		}
		pluginRoutes();
		modelRoutes();
		instanceRoutes();
#ifdef CASIOEMU_SERVER_ONLINE
		onlineRoutes();
#endif
		route("GET","/api/startup", [](const Request&,Response& res) {
			reply(res,{{"notice",startup_copyright_warn},{"licenses",licenses_str},
				{"tag",GIT_LATEST_TAG},{"commit",GIT_COMMIT_HASH}});
		});
	}
};
}
