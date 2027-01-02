#pragma once
#include "LocalModels.hpp"
#include "Base64.hpp"
#include "PluginListeners.hpp"
#include "InstanceManager.hpp"
#include "PanelResource.hpp"
#include "FrontendAssets.hpp"
#include "Platform/Diagnostics.hpp"
#include "Ext/3rd_licenses.h"
#include "git_info.h"
#include <chrono>
#include <regex>
#ifdef CASIOEMU_SERVER_ONLINE
#include "OnlineModels.hpp"
#include "Online/UpdateChecker.h"
#endif

namespace casioemu::server {
class HttpRoutes {
	using Request=net::Request;
	using Response=net::Response;
	static std::string packagePassword(const Request& req) {
		const auto encoded=req.headers.find("x-casioemu-package-password-base64");
		if(encoded==req.headers.end())return req.get_header_value("X-CasioEmu-Package-Password");
		try { return base64::fromBase64(encoded->second,2048); }
		catch(const std::invalid_argument&) { throw ServiceError(Failure::invalid,"password-invalid"); }
	}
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
	PluginListeners& plugins;
	std::mutex localeMutex;
	std::string launcherLocale="en_US";
	const unsigned generation;
	// Unlike generation, this also changes when the whole process restarts.
	const int64_t serviceId=std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
    const unsigned mainPort;
    const bool desktopMode;
	const bool modelTransfer;

	void pluginRoutes() {
		route("PUT","/api/settings/locale",[this](const Request& req,Response& res) {
			static const std::regex localeId("[a-z]{2}_[A-Z]{2}");
			if (req.body.size()!=5 || !std::regex_match(req.body,localeId)) {res.status=400;return;}
			std::lock_guard guard(localeMutex);
			launcherLocale=req.body;
			res.status=204;
		});
		route("GET","/api/plugins",[this](const Request& req,Response& res) {
			auto items=plugins.list();
			catalog.pluginFailures(items,localClient(req));
			reply(res,items);
		});
		route("PUT","/api/plugins/([A-Za-z0-9_-]+)",[this](const Request& req,Response& res) {
			res.status=req.body.size()<=16384 && plugins.save(req.parameter,Json::parse(req.body,nullptr,false))?204:400;
		});
        route("POST","/api/plugins/([A-Za-z0-9_-]+)/restart",[this](const Request& req,Response& res) {
            res.status=plugins.reload(req.parameter);
        });
    }

public:
    Response pluginEndpoint(const Request& req,unsigned port) {
        const auto endpoint=req.path.starts_with('/') ? req.path.substr(1) : std::string{};
        Response res;
        res.set_header("Cache-Control","no-store");
        if (endpoint.empty() || !plugins.modules.endpoint(endpoint,port)) {res.status=404;return res;}
        if (req.method=="GET" || req.method=="HEAD") {
            res.status=405;
            res.set_header("Allow","POST");
            return res;
        }
        if (req.method!="POST") {res.status=404;return res;}
        if (req.body.size()>net::pluginBodyBytes) {res.status=413;return res;}
        try {
            // Preserve access to online instances only for a direct local
            // client on this listener (not for traffic arriving via a proxy).
            const bool includeOnline=directHost(req,port) &&
                (!req.headers.contains("origin") || req.get_header_value("Origin")=="http://"+req.get_header_value("Host"));
            auto result=plugins.modules.post(endpoint,port,req.body,[this,includeOnline](const auto& method,const auto& args,const CE_Stream* io){
                return instances.pluginRequest(method,args,io,includeOnline);
            });
            res.status=result.at("status");
            if (result.contains("body")) reply(res,result.at("body"));
        } catch (...) {exception(req,res,std::current_exception());}
        return res;
    }

private:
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
			auto status=online.status();
			status["serviceId"]=serviceId;
			reply(res,status);
		});
		route("GET","/api/online/models", [this](const Request& req,Response& res) {
			if (!localClient(req)) {res.status=403;return;}
			auto listing=online.list();
			listing["serviceId"]=serviceId;
			reply(res,listing);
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
			listing["serviceId"]=serviceId;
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
		route("POST","/api/local/import-files", [this](const Request& req,Response& res) {
			if (!modelTransfer) {res.status=403;return;}
			if (req.body.empty() || req.body.size()>net::requestBodyLimit(req.path)) {res.status=413;return;}
			local.importFiles(req.body);
			res.status=201;
		});
		route("POST","/api/local/import", [this](const Request& req,Response& res) {
			if (!modelTransfer) {res.status=403;return;}
			if (req.body.empty() || req.body.size()>net::requestBodyLimit(req.path)) {res.status=413;return;}
			local.importModel(req.body,req.get_header_value("X-CasioEmu-Package-Name"),
				packagePassword(req));
			res.status=201;
		});
		route("POST","/api/local/clone/([0-9]{1,20})", [this](const Request& req,Response& res) {
			auto options=Json::parse(req.body,nullptr,false);
			if (!options.is_object() || !options["folder"].is_string() || !options["name"].is_string() ||
				!options["saves"].is_boolean()) {res.status=400;return;}
			reply(res,local.cloneModel(req.parameter,options));
		});
		route("DELETE","/api/local/models/([0-9]{1,20})", [this](const Request& req,Response& res) {
			local.deleteModel(req.parameter);
			res.status=204;
		});
		route("POST","/api/local/export/([0-9]+)", [this](const Request& req,Response& res) {
			if (!modelTransfer) {res.status=403;return;}
			res.set_header("Cache-Control","no-store");
			res.set_content(local.exportModel(req.parameter,packagePassword(req)),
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
		route("GET","/api/settings/logs/export",[](const Request&,Response& res) {
			try {
				auto snapshot=logger::ExportLogs();
				res.file=std::move(snapshot.file);
				res.fileSize=snapshot.size;
				res.set_header("Content-Type","text/plain; charset=utf-8");
				res.set_header("Content-Disposition","attachment; filename=CasioEmu-diagnostics.txt");
				res.set_header("Cache-Control","no-store");
			} catch (...) { res.status=503;reply(res,{{"error","diagnostics-unavailable"}}); }
		});
		route("GET","/api/settings/lcd",[this](const Request&,Response& res) {
			reply(res,instances.slots.displaySettings());
		});
		route("GET","/api/settings/lcd/rates",[](const Request&,Response& res) {
			reply(res,lcd_platform::kFrameRates);
		});
		route("PUT","/api/settings/lcd",[this](const Request& req,Response& res) {
			if (req.body.size()>lcd_platform::kSettingsBytes) { res.status=413; return; }
			auto value=Json::parse(req.body,nullptr,false);
			if (!lcd_platform::ValidSettings(value)) { res.status=400; return; }
			instances.slots.saveDisplaySettings(value);
			res.status=204;
		});
		route("GET","/api/service",[this](const Request&,Response& res) {
			reply(res,{{"generation",generation}});
		});
		if (!desktopMode) route("POST","/api/service/restart",[this](const Request&,Response& res) {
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
		if(req.path.empty() || req.path.front()!='/' || req.path.size()>net::maxPathBytes) return;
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
	Json pluginLocale() {
		std::lock_guard guard(localeMutex);
		return launcherLocale;
	}

	HttpRoutes(LocalModels& models,InstanceManager& manager,PluginListeners& listeners,unsigned port,unsigned generation,bool modelTransfer,bool desktop)
		: catalog(manager.catalog), local(models), instances(manager),
		  localHost("127.0.0.1:"+std::to_string(port)), localhostAlias("localhost:"+std::to_string(port)),
		  plugins(listeners),generation(generation),mainPort(port),desktopMode(desktop),modelTransfer(modelTransfer)
#ifdef CASIOEMU_SERVER_ONLINE
		  ,online(manager,localHost,desktop)
#endif
	{}

    void cancelAuthorization() {
#ifdef CASIOEMU_SERVER_ONLINE
        if (desktopMode) online.cancelDesktop();
#endif
    }
#ifdef __ANDROID__
    void completeAndroidAuthorization(const std::string& grant) {
#ifdef CASIOEMU_SERVER_ONLINE
        online.completeAndroid(grant);
#endif
    }
#endif
    bool canOpenVerification(std::string_view url) {
#ifdef CASIOEMU_SERVER_ONLINE
        return desktopMode && online.canOpenVerification(url);
#else
        return false;
#endif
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
		if ((req.method!="GET" && req.method!="HEAD") || req.path.size()>net::maxPathBytes) return res;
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
			if(req.path.size()>net::maxPathBytes) {res.status=400;emptyError(req,res);return res;}
			const auto method=req.method=="HEAD"?"GET":req.method;
			std::smatch match;
			for(const auto& route:routes) {
				if(method!=route.method || !std::regex_match(req.path,match,route.path)) continue;
				if(match.size()>1) req.parameter=match[1].str();
				route.handle(req,res);
				if(res.status>=400) emptyError(req,res);
				return res;
			}
            if (!desktopMode && !req.desktop && req.path.size()>1 && req.path.find('/',1)==std::string::npos) {
                auto endpoint=req.path.substr(1);
                if (plugins.modules.endpoint(endpoint,mainPort)) return pluginEndpoint(req,mainPort);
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
