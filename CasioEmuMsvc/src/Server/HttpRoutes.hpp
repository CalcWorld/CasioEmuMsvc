#pragma once
#include "LocalModels.hpp"
#include "InstanceManager.hpp"
#include "PanelResource.hpp"
#include "Ext/3rd_licenses.h"
#include "git_info.h"
#ifdef CASIOEMU_SERVER_ONLINE
#include "OnlineModels.hpp"
#include "StartupUi/UpdateChecker.h"
#endif

namespace casioemu::server {
class HttpRoutes {
	using Request=httplib::Request;
	using Response=httplib::Response;
	Catalog& catalog;
	LocalModels& local;
	InstanceManager& instances;
	const std::string localHost, localhostAlias;
#ifdef CASIOEMU_SERVER_ONLINE
	OnlineModels online;
	UpdateChecker updateChecker;
#endif

	bool directHost(const Request& req) const {
		const auto host=req.get_header_value("Host");
		return req.remote_addr=="127.0.0.1" && (host==localHost || host==localhostAlias) &&
			!req.has_header("Forwarded") && !req.has_header("X-Forwarded-Host") &&
			!req.has_header("X-Forwarded-For") && !req.has_header("X-Forwarded-Proto");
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
	void onlineRoutes(httplib::Server& server) {
		server.Get("/api/online/status", [this](const Request& req,Response& res) {
			if (!directHost(req)) {res.status=403;return;}
			reply(res,online.status());
		});
		server.Get("/api/online/models", [this](const Request& req,Response& res) {
			if (!directHost(req)) {res.status=403;return;}
			reply(res,online.list());
		});
		server.Post("/api/online/([a-z]+)", [this](const Request& req,Response& res) {
			if (!directOrigin(req) || req.get_header_value("X-CasioEmu-Local-Manager")!="1") {res.status=403;return;}
			auto result=online.command(req.matches[1].str(),req.body);
			if (result.is_null()) res.status=204;
			else reply(res,result);
		});
		server.Get("/online-approval/([0-9]+)", [this](const Request& req,Response& res) {
			if (!directHost(req) || req.get_header_value("Host")!=localHost) {res.status=403;return;}
			online.approve(req.matches[1].str(),req.get_param_value("approval_grant"));
			res.set_header("Cache-Control","no-store");
			res.set_redirect("/");
		});
		server.Get("/api/startup/update", [this](const Request&, Response& res) {
			updateChecker.Start();
			if(!updateChecker.Ready()) {res.set_header("Cache-Control","no-store");res.status=202;return;}
			const auto result=updateChecker.TakeResult(false);
			if(result.tag.empty()) {res.set_header("Cache-Control","no-store");res.status=204;return;}
			reply(res,{{"tag",result.tag},{"url",result.url},{"title",result.title},{"notes",result.notes}});
		});
	}
#endif

	void modelRoutes(httplib::Server& server) {
		server.Get("/api/local/models", [this](const Request& req,Response& res) {
			auto listing=catalog.list();
#ifdef CASIOEMU_SERVER_ONLINE
			listing["onlineModels"]=directHost(req);
#endif
			reply(res,listing);
		});
		server.Post("/api/local/refresh", [this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			local.scan();
			res.status=204;
		});
		server.Post("/api/local/import", [this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			if (req.body.empty() || req.body.size()>16*1024*1024) {res.status=413;return;}
			local.importModel(req.body,req.get_header_value("X-CasioEmu-Package-Name"),
				req.get_header_value("X-CasioEmu-Package-Password"));
			res.status=201;
		});
		server.Post("/api/local/export/([0-9]+)", [this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			res.set_header("Cache-Control","no-store");
			res.set_content(local.exportModel(req.matches[1].str(),req.get_header_value("X-CasioEmu-Package-Password")),
				"application/octet-stream");
		});
		server.Get("/api/local/editor/([0-9]{1,20})", [this](const Request& req,Response& res) {
			if (req.get_header_value("X-CasioEmu-Local-Manager")!="1") {res.status=403;return;}
			reply(res,local.editor(req.matches[1].str()));
		});
		server.Get("/api/local/editor/([0-9]{1,20})/panel", [this](const Request& req,Response& res) {
			localPanel(local.editorPanel(req.matches[1].str()),res);
		});
		server.Put("/api/local/editor/([0-9]{1,20})", [this](const Request& req,Response& res) {
			if (!localRequest(req)) {res.status=403;return;}
			if (req.body.empty() || req.body.size()>4*1024*1024) {res.status=413;return;}
			auto change=Json::parse(req.body,nullptr,false);
			if (change.is_discarded()) {res.status=400;return;}
			reply(res,local.save(req.matches[1].str(),change));
		});
		server.Get("/api/local/models/([0-9]+)/panel", [this](const Request& req,Response& res) {
			localPanel(local.panel(req.matches[1].str()),res);
		});
	}

	void instanceRoutes(httplib::Server& server) {
		server.Get("/api/instances", [this](const Request& req,Response& res) {
			reply(res,catalog.instances(directHost(req)));
		});
		server.Post("/api/local/launch", [this](const Request& req, Response& res) {
			if (req.body.empty() || req.body.size()>20 || req.body.find_first_not_of("0123456789")!=std::string::npos) {res.status=400;return;}
			instances.launchLocal(req.body);
			res.status=204;
		});
		server.Delete("/api/instances/([0-9]+)", [this](const Request& req, Response& res) {
			auto entry = catalog.find(req.matches[1].str());
			if (!entry) { res.status = 404; return; }
			if (entry->folder.empty() && !directOrigin(req)) {res.status=403;return;}
			res.status=instances.stop(entry)?204:202;
		});
		server.Get("/api/instances/([0-9]+)/panel", [this](const Request& req, Response& res) {
			auto entry = catalog.find(req.matches[1].str());
			if (!entry) { res.status = 404; return; }
#ifdef CASIOEMU_SERVER_ONLINE
			if (entry->folder.empty()) {
				if (!directHost(req)) {res.status=403;return;}
				panelHeaders(res);
				res.set_content(entry->renderedPanel,entry->panelMime);
				return;
			}
#endif
			localPanel(entry->instancePanel(),res);
		});
		server.WebSocket("/worker/([0-9]+)/([0-9]+)", [this](const Request& req, Socket& ws) {
			if (auto entry = catalog.find(req.matches[1].str()))
				if (auto instance = entry->get()) {
#ifdef CASIOEMU_SERVER_ONLINE
					if (entry->folder.empty()) { instance->attach(ws,req.matches[2].str(),entry->onlinePayload); return; }
#endif
					instance->attach(ws, req.matches[2].str(), entry->folder.string());
				}
		});
		server.WebSocket("/ws", [this](const Request& req, Socket& ws) {
			if (auto entry = catalog.find(req.get_param_value("id")))
				if (!entry->folder.empty() || directOrigin(req))
					if (auto instance = entry->get()) instance->client(ws);
		});
	}

public:
	HttpRoutes(LocalModels& models,InstanceManager& manager,int port)
		: catalog(manager.catalog), local(models), instances(manager),
		  localHost("127.0.0.1:"+std::to_string(port)), localhostAlias("localhost:"+std::to_string(port))
#ifdef CASIOEMU_SERVER_ONLINE
		  ,online(manager,localHost)
#endif
	{}

	void mount(httplib::Server& server) {
		server.set_error_handler(emptyError);
		server.set_exception_handler(exception);
		modelRoutes(server);
		instanceRoutes(server);
#ifdef CASIOEMU_SERVER_ONLINE
		onlineRoutes(server);
#endif
		server.Get("/api/startup", [](const Request&,Response& res) {
			reply(res,{{"notice",startup_copyright_warn},{"licenses",licenses_str},
				{"tag",GIT_LATEST_TAG},{"commit",GIT_COMMIT_HASH}});
		});
	}
};
}
