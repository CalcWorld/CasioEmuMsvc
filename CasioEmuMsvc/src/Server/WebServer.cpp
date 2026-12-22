#define NOMINMAX
#include "Arguments.hpp"
#include "AppRuntime.hpp"
#include "Protocol.hpp"
#include "Worker.hpp"
#include "Platform/Clock.hpp"
#include <csignal>
#include <future>

namespace {
std::atomic<bool> stopping{false};
static_assert(std::atomic<bool>::is_always_lock_free);
void stopServer(int) { stopping.store(true); }
}

int RunWebServer(const std::map<std::string, std::string>& args, const char* executable) try {
	using namespace casioemu::server;
	using namespace std::chrono_literals;
#ifndef _WIN32
	std::signal(SIGPIPE,SIG_IGN);
#endif
	if (args.count("worker")) return runWorker(args.at("worker"),executable);
	RuntimeConfig config(args,executable);
	const auto address="http://"+(config.host.find(':')==std::string::npos ? config.host : "["+config.host+"]")+":"+std::to_string(config.port);
	std::signal(SIGINT,stopServer);
	std::signal(SIGTERM,stopServer);
	// Each generation owns a fresh thread-local uWS loop, routes and plugin modules.
	auto serve=[&](unsigned generation) {
		AppRuntime runtime(config,executable,generation);
		casioemu::net::Service service;
		service.host=config.host;
		service.port=config.port;
		service.maxPayload=wire::maxPacketBytes;
		service.http=[&](auto& req){return runtime.dispatch(req);};
		service.connect=[&](const auto& req,auto wake){return runtime.connect(req,std::move(wake));};
		service.onListen=[&] {
			runtime.selected(!generation);
			runtime.startListeners();
			printf("CasioEmu %s/ (%zu models)\n",address.c_str(),runtime.modelCount());
			fflush(stdout);
		};
		return service.run(stopping);
	};
	for (unsigned generation=0; !stopping; ++generation) {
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
