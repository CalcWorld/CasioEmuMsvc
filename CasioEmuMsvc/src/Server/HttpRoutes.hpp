#pragma once
#include "LocalModels.hpp"
#include "Plugins.hpp"
#include "InstanceManager.hpp"
#include "PanelResource.hpp"
#include "Ext/3rd_licenses.h"
#include "git_info.h"
#include <regex>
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
	const bool modelTransfer;

	void pluginRoutes() {
		route("GET","/api/plugins",[this](const Request& req,Response& res) {
			auto items=plugins.list();
			if (directHost(req)) catalog.pluginFailures(items);
			reply(res,items);
		});
		route("PUT","/api/plugins/([A-Za-z0-9_-]+)",[this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			res.status=req.body.size()<=16384 && plugins.save(req.parameter,Json::parse(req.body,nullptr,false))?204:400;
		});
		for (const auto& endpoint:plugins.endpoints()) {
			const auto path="/"+endpoint;
			route("GET",path.c_str(),[](const Request&,Response& res) {
				res.status=405;
				res.set_header("Allow","POST");
			});
			route("POST",path.c_str(),[this,endpoint](const Request& req,Response& res) {
				if (!directHost(req) || (req.headers.contains("origin") && !directOrigin(req))) {res.status=403;return;}
				if (req.body.size()>65536) {res.status=413;return;}
				auto result=plugins.post(endpoint,req.body);
				res.status=result.at("status");
				if (result.contains("body")) reply(res,result.at("body"));
			});
		}
	}
#ifdef CASIOEMU_SERVER_ONLINE
	OnlineModels online;
	UpdateChecker updateChecker;
#endif

	bool directHost(const Request& req) const {
		const auto host=req.get_header_value("Host");
		return req.remote_addr=="127.0.0.1" && (host==localHost || host==localhostAlias) &&
			!req.headers.contains("forwarded") && !req.headers.contains("x-forwarded-host") &&
			!req.headers.contains("x-forwarded-for") && !req.headers.contains("x-forwarded-proto");
	}
	bool directOrigin(const Request& req) const {
		return directHost(req) && req.get_header_value("Origin")=="http://"+req.get_header_value("Host");
	}
	bool localRequest(const Request& req) const {
		const auto host=req.get_header_value("Host");
		const auto origin=req.get_header_value("Origin");
		return !host.empty() && (origin=="http://"+host || origin=="https://"+host)
			&& req.get_header_value("X-CasioEmu-Local-Manager")=="1";
	}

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
			if (!directHost(req)) {res.status=403;return;}
			reply(res,online.status());
		});
		route("GET","/api/online/models", [this](const Request& req,Response& res) {
			if (!directHost(req)) {res.status=403;return;}
			reply(res,online.list());
		});
		route("POST","/api/online/([a-z]+)", [this](const Request& req,Response& res) {
			if (!directOrigin(req) || req.get_header_value("X-CasioEmu-Local-Manager")!="1") {res.status=403;return;}
			auto result=online.command(req.parameter,req.body);
			if (result.is_null()) res.status=204;
			else reply(res,result);
		});
		route("GET","/online-approval/([0-9]+)", [this](const Request& req,Response& res) {
			if (!directHost(req) || req.get_header_value("Host")!=localHost) {res.status=403;return;}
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
			listing["onlineModels"]=directHost(req);
#endif
			reply(res,listing);
		});
		route("POST","/api/local/refresh", [this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			local.scan();
			res.status=204;
		});
		route("POST","/api/local/import", [this](const Request& req,Response& res) {
			if (!modelTransfer || !localRequest(req)) {res.status=403;return;}
			if (req.body.empty() || req.body.size()>16*1024*1024) {res.status=413;return;}
			local.importModel(req.body,req.get_header_value("X-CasioEmu-Package-Name"),
				req.get_header_value("X-CasioEmu-Package-Password"));
			res.status=201;
		});
		route("POST","/api/local/export/([0-9]+)", [this](const Request& req,Response& res) {
			if (!modelTransfer || !localRequest(req)) {res.status=403;return;}
			res.set_header("Cache-Control","no-store");
			res.set_content(local.exportModel(req.parameter,req.get_header_value("X-CasioEmu-Package-Password")),
				"application/octet-stream");
		});
		route("GET","/api/local/editor/([0-9]{1,20})", [this](const Request& req,Response& res) {
			if (req.get_header_value("X-CasioEmu-Local-Manager")!="1") {res.status=403;return;}
			reply(res,local.editor(req.parameter));
		});
		route("PUT","/api/local/editor/([0-9]{1,20})", [this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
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
		route("POST","/api/service/restart",[this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			reply(res,{{"generation",generation}});
			res.status=202;
			res.restart=true;
		});
		route("POST","/api/instances/([0-9]+)/restart",[this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			auto entry=catalog.find(req.parameter);
			if (!entry) {res.status=404;return;}
			if (entry->folder.empty() && !directOrigin(req)) {res.status=403;return;}
			auto current=entry->get();
			if (!current) {res.status=409;return;}
			auto next=entry->start(instances.executable,instances.slots,nullptr,current);
			if (!next) {res.status=409;return;}
			res.status=InstanceManager::ready(next,true)?204:503;
		});
		route("GET","/api/instances", [this](const Request& req,Response& res) {
			reply(res,catalog.instances(directHost(req)));
		});
		route("POST","/api/local/launch", [this](const Request& req, Response& res) {
			if (req.body.empty() || req.body.size()>20 || req.body.find_first_not_of("0123456789")!=std::string::npos) {res.status=400;return;}
			instances.launchLocal(req.body);
			res.status=204;
		});
		route("DELETE","/api/instances/([0-9]+)", [this](const Request& req, Response& res) {
			auto entry = catalog.find(req.parameter);
			if (!entry) { res.status = 404; return; }
			if (entry->folder.empty() && !directOrigin(req)) {res.status=403;return;}
			res.status=instances.stop(entry)?204:202;
		});
		route("GET","/api/instances/([0-9]+)/panel", [this](const Request& req, Response& res) {
			auto entry = catalog.find(req.parameter);
			if (!entry) { res.status = 404; return; }
#ifdef CASIOEMU_SERVER_ONLINE
			if (entry->folder.empty()) {
				if (!directHost(req)) {res.status=403;return;}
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
		if(webroot.empty() || req.path.empty() || req.path.front()!='/' || req.path.size()>2048) return;
		auto path=req.path.substr(1);
		if(path.empty() || path=="emu" || path=="emu/" || path=="debugger" || path=="debugger/") path="index.html";
		// Only serve real files below the public directory. Reject Windows
		// drive names, UNC paths, alternate streams and path traversal.
		if(path.find_first_of("\\:%")!=std::string::npos || path.starts_with('/') ||
			path.find("..")!=std::string::npos || path.find('\0')!=std::string::npos) return;
		std::error_code error;
		auto file=fs::canonical(webroot/path,error);
		if(error || !fs::is_regular_file(file,error)) return;
		const auto relative=file.lexically_relative(webroot);
		if(relative.empty() || *relative.begin()=="..") return;
		static const std::map<std::string,std::string> mime={
			{".html","text/html; charset=utf-8"},{".js","text/javascript"},{".mjs","text/javascript"},
			{".css","text/css"},{".json","application/json"},{".png","image/png"},{".svg","image/svg+xml"},
			{".ico","image/x-icon"},{".jpg","image/jpeg"},{".webp","image/webp"},{".wasm","application/wasm"},
			{".woff","font/woff"},{".woff2","font/woff2"},{".ttf","font/ttf"},{".txt","text/plain"}
		};
		auto type=mime.find(file.extension().string());
		auto in=std::make_shared<std::ifstream>(file,std::ios::binary|std::ios::ate);
		const auto end=in->tellg();
		if(end<0 || static_cast<uintmax_t>(end)>SIZE_MAX) return;
		in->seekg(0);
		static const std::regex hashedAsset(R"(^assets/[^/]+-[A-Za-z0-9_-]{8}\.[A-Za-z0-9]+$)");
		const auto revision=fileHash(*in);
		if (revision.empty()) return;
		res.file=std::move(in);
		res.fileSize=static_cast<size_t>(end);
		res.status=200;
		cacheResource(req,res,revision,std::regex_match(path,hashedAsset));
		res.set_header("Content-Type",type==mime.end()?"application/octet-stream":type->second);
	}

public:
	HttpRoutes(LocalModels& models,InstanceManager& manager,int port,unsigned generation,bool modelTransfer)
		: catalog(manager.catalog), local(models), instances(manager),
		  localHost("127.0.0.1:"+std::to_string(port)), localhostAlias("localhost:"+std::to_string(port)),
		  plugins(manager.executable,"service",[this](const auto& method,const auto& args,const CE_Stream* io){return instances.pluginRequest(method,args,io);}),generation(generation),modelTransfer(modelTransfer)
#ifdef CASIOEMU_SERVER_ONLINE
		  ,online(manager,localHost)
#endif
	{}

	void mount(net::Service& service,const fs::path& root) {
		if (!root.empty()) {
			webroot=fs::canonical(root);
			if(!fs::is_directory(webroot)) throw std::runtime_error("Invalid webroot");
		}
		service.connect=[this](const Request& req,net::Wake wake)->net::Session {
			auto entry=catalog.find(req.id);
			if(entry && (!entry->folder.empty() || directOrigin(req)))
				if(auto instance=entry->get()) return instance->client(std::move(wake),directOrigin(req));
			return {};
		};
		service.http=[this](Request& req) {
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
				res.status=404;
				if(method=="GET" && !req.path.starts_with("/api/")) staticFile(req,res);
				if(res.status>=400) emptyError(req,res);
			} catch(...) {exception(req,res,std::current_exception());}
			return res;
		};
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
