#define NOMINMAX
#include "Arguments.hpp"
#include "HttpRoutes.hpp"
#include "Worker.hpp"
#include "Platform/Clock.hpp"
#include <charconv>
#include <csignal>

namespace {
std::atomic<bool> stopping{false};
static_assert(std::atomic<bool>::is_always_lock_free);
void stopServer(int) { stopping.store(true); }
}

int RunWebServer(const std::map<std::string, std::string>& args, const char* executable) try {
	using namespace casioemu::server;
	using namespace std::chrono_literals;
	if (args.count("worker")) return runWorker(args.at("worker"));
	const auto portText = args.count("ws") ? args.at("ws") : "8796";
	int port = 0;
	auto end = portText.data() + portText.size();
	auto result = std::from_chars(portText.data(), end, port);
	if (result.ec != std::errc{} || result.ptr != end || port < 1 || port > 65535)
		throw std::runtime_error("Invalid ws port");
	const auto root = args.count("webroot") ? args.at("webroot") : "frontend/dist";
	auto models = args.count("models") ? fs::path(args.at("models")) : fs::path("models");
	if (!args.count("models") && !fs::exists(models))
		models = fs::absolute(executable).parent_path()/"models";
	Catalog catalog;
	LocalModels local(catalog,models);
	if (fs::is_directory(models)) local.scan(true);
	if (args.count("model")) catalog.add(args.at("model"),true,true);

	InstanceManager instances{catalog,executable,portText};
	HttpRoutes routes(local,instances,port);
	httplib::Server server;
	server.new_task_queue = [] { return new httplib::ThreadPool(8, 128); };
	if (!server.set_mount_point("/", root)) throw std::runtime_error("Cannot mount " + root);
	server.Get("/(emu|debugger)/?", [&](const httplib::Request&, httplib::Response& res) {
		res.set_file_content((fs::path(root)/"index.html").string());
	});
	routes.mount(server);
	server.set_tcp_nodelay(true);
	if (!server.bind_to_port("127.0.0.1", port)) throw std::runtime_error("Cannot bind local port");
	std::signal(SIGINT, stopServer);
	std::signal(SIGTERM, stopServer);
	std::thread network([&] {
		server.listen_after_bind();
		stopping = true;
	});
	std::jthread firmware([&](std::stop_token stop){catalog.inspectWaiting(stop);});
	printf("CasioEmu http://127.0.0.1:%d/ (%zu models)\n", port, catalog.list()["models"].size());
	fflush(stdout);
	if (!catalog.selected.empty()) instances.start(catalog.selected);
	while (!stopping) casioemu::platform::SleepMs(100);
	catalog.stopAll();
	server.stop();
	network.join();
	return 0;
} catch (const std::exception& error) {
	fprintf(stderr, "Headless startup failed: %s\n", error.what());
	return 1;
}
