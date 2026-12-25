#define NOMINMAX
#include "Arguments.hpp"
#include "AppRuntime.hpp"
#include "Protocol.hpp"
#include "Worker.hpp"
#include "Platform/Clock.hpp"
#include "Platform/Log.hpp"
#include "ModelResourceStore.h"
#ifdef _WIN32
#include <windows.h>
#endif
#include <csignal>
#include <future>

namespace {
std::atomic<bool> stopping{false};
static_assert(std::atomic<bool>::is_always_lock_free);
void stopServer(int) { stopping.store(true); }
#ifdef _WIN32
BOOL WINAPI stopConsole(DWORD event) {
	if(event!=CTRL_C_EVENT && event!=CTRL_BREAK_EVENT)return FALSE;
	stopping.store(true); // No logging, locks or allocation in the handler.
	return TRUE;
}
struct ConsoleControl {
	ConsoleControl(){SetConsoleCtrlHandler(nullptr,FALSE);SetConsoleCtrlHandler(stopConsole,TRUE);}
	~ConsoleControl(){SetConsoleCtrlHandler(stopConsole,FALSE);}
};
#endif
}

int RunWebServer(const std::map<std::string, std::string>& args, const char* executable) try {
	using namespace casioemu::server;
	using namespace std::chrono_literals;
#ifndef _WIN32
	std::signal(SIGPIPE,SIG_IGN);
#endif
	if (args.count("worker")) {
		const auto result=runWorker(args.at("worker"),executable);
		if(result)casioemu::logger::Error("Worker","Worker stopped with status %d",result);
		return result;
	}
#ifdef _WIN32
	ConsoleControl control;
#endif
	RuntimeConfig config(args,executable);
	const auto address="http://"+(config.host.find(':')==std::string::npos ? config.host : "["+config.host+"]")+":"+std::to_string(config.port);
#ifndef _WIN32
	std::signal(SIGINT,stopServer);
#endif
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
			// Keep the human-readable service address on the terminal. The
			// public diagnostic file does not need network addresses.
			printf("CasioEmu %s/ (%zu models)\n",address.c_str(),runtime.modelCount());
			fflush(stdout);
			casioemu::logger::Info("Server","Listener ready on port %u (%zu models)",config.port,runtime.modelCount());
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
	if (const auto* model=dynamic_cast<const casioemu::ModelDiagnosticError*>(&error))
		casioemu::logger::Error("Server","Headless startup or worker initialization failed: %s",model->diagnostic.c_str());
	else
		casioemu::logger::Error("Server","Headless startup or worker initialization failed");
	// Detailed exception text stays local to an invoking terminal, never in
	// the stored/public diagnostics; it may contain model paths.
	fprintf(stderr, "Headless startup failed: %s\n", error.what());
	return 1;
}
