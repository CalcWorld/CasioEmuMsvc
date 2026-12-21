#define NOMINMAX
#include "Arguments.hpp"
#include "ServerControl.hpp"
#include "HttpRoutes.hpp"
#include "Worker.hpp"
#include "Platform/Clock.hpp"
#include <charconv>
#include <csignal>
#include <future>

namespace {
std::atomic<bool> stopping{false};
static_assert(std::atomic<bool>::is_always_lock_free);
void stopServer(int) { stopping.store(true); }
}

int RunWebServer(const std::map<std::string, std::string>& args, const char* executable, casioemu::server::ServerControl* desktop) try {
	using namespace casioemu::server;
	using namespace std::chrono_literals;
#ifndef _WIN32
	std::signal(SIGPIPE,SIG_IGN);
#endif
	if (args.count("worker")) return runWorker(args.at("worker"),executable);
	auto number=[&](const char* key,unsigned fallback,unsigned min,unsigned max) {
		if (!args.contains(key)) return fallback;
		const auto& text=args.at(key);
		const auto end=text.data()+text.size();
		unsigned value=0;
		const auto parsed=std::from_chars(text.data(),end,value);
		if (parsed.ec!=std::errc{} || parsed.ptr!=end || value<min || value>max)
			throw std::runtime_error(std::string("Invalid ")+key);
		return value;
	};
	if (args.contains("ws")) throw std::runtime_error("Use port= instead of ws=");
	const auto port=number("port",defaultPort,1,65535);
	const auto limit=number("max_instances",0,0,UINT32_MAX);
	const bool modelTransfer=number("model_transfer",1,0,1)!=0;
	const auto host=args.contains("host") ? args.at("host") : "127.0.0.1";
	if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_:")!=std::string::npos)
		throw std::runtime_error("Invalid host");
	const auto address="http://"+(host.find(':')==std::string::npos ? host : "["+host+"]")+":"+std::to_string(port);
	fs::path root="frontend/dist";
	if (args.count("webroot")) {
		root=args.at("webroot");
		if (root.empty()) throw std::runtime_error("Invalid webroot");
	} else if (!fs::exists(root)) root.clear();
	auto models = args.count("models") ? fs::path(args.at("models")) : fs::path("models");
	if (!args.count("models") && !fs::exists(models))
		models = fs::absolute(executable).parent_path()/"models";
	if (!desktop) {
		std::signal(SIGINT,stopServer);
		std::signal(SIGTERM,stopServer);
	}
	auto& shutdown = desktop ? desktop->stopping : stopping;
	// Each generation owns a fresh thread-local uWS loop, routes and plugin modules.
	auto serve=[&](unsigned generation) {
		Catalog catalog;
		LocalModels local(catalog,models);
		if (fs::is_directory(models)) local.scan(true);
		if (args.count("model")) catalog.add(args.at("model"),true,true);

		InstanceManager instances{catalog,executable,{limit}};
		HttpRoutes routes(local,instances,port,generation,modelTransfer);
		casioemu::net::Service service;
		service.host=host;
		service.port=port;
		service.maxPayload=wire::maxPacketBytes;
		routes.mount(service,root);
		std::jthread firmware([&](std::stop_token stop){catalog.inspectWaiting(stop);});
		// Detach before destroying the catalog, including failed restarts.
		struct Registration {
			ServerControl* host;
			~Registration() {
				if (!host) return;
				std::lock_guard lock(host->mutex);
				host->closeInstance = {};
			}
		} registration{desktop};
		service.onListen=[&] {
			if(!generation && !catalog.selected.empty() && !instances.start(catalog.selected))
				throw std::runtime_error("Cannot launch selected model");
			if (desktop) {
				std::lock_guard lock(desktop->mutex);
				desktop->closeInstance = [&](const std::string& id) {
					if (auto entry=catalog.find(id))
						if (auto instance=entry->get()) instance->stop();
				};
				if (!generation) {
					desktop->selected=catalog.selected;
					if (auto model=catalog.find(catalog.selected)) {
						std::lock_guard modelLock(model->mutex);
						desktop->width=model->info.at("width");
						desktop->height=model->info.at("height");
					}
					desktop->ready();
				}
			}
			printf("CasioEmu %s/ (%zu models)\n",address.c_str(),catalog.list()["models"].size());
			fflush(stdout);
		};
		bool restart=service.run(shutdown);
		catalog.stopAll();
		return restart;
	};
	for (unsigned generation=0; !shutdown; ++generation) {
		std::packaged_task<bool(unsigned)> task(serve);
		auto restart=task.get_future();
		std::thread(std::move(task),generation).join();
		if (!restart.get()) break;
	}
	return 0;
} catch (const std::exception& error) {
	fprintf(stderr, "Headless startup failed: %s\n", error.what());
	return 1;
}
