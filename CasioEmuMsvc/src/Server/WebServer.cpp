#define NOMINMAX
#include "Platform/Clock.hpp"
#include "../../../McpPlugin/httplib.h"
#include "../../../McpPlugin/json.hpp"
#include "API/NativeSession.hpp"
#include "ModelConfig.h"
#include "CoreProcess.hpp"
#include "Subscriptions.hpp"
#include <charconv>
#include <csignal>
#include <deque>
#include <set>
#include <random>

namespace {
using namespace casioemu;
using Json = nlohmann::json;
using Socket = httplib::ws::WebSocket;
namespace fs = std::filesystem;
using namespace std::chrono_literals;
std::atomic<bool> stopping{false};
static_assert(std::atomic<bool>::is_always_lock_free);
void stopServer(int) { stopping.store(true); }

Json rect(Rect r) { return {r.x, r.y, r.w, r.h}; }

Json describe(const ModelInfo& model, const NativeSession& core) {
	const auto& face = model.sprites.at("rsd_interface");
	// Segmented Solar II models can consist entirely of status sprites.
	const SpriteInfo empty{};
	const auto& pixel = model.sprites.count("rsd_pixel") ? model.sprites.at("rsd_pixel") : empty;
	Json keys = Json::array(), icons = Json::array();
	std::string defs;
	for (const auto& button : model.buttons) {
		keys.push_back({button.kiko, button.keyname, rect(button.rect), button.svg_shape});
		if (defs.empty()) defs = button.svg_defs;
	}
	for (int i = 0; i < core.screen->GetStatusAlphaCount(); ++i) {
		const char* name = core.screen->StatusSpriteName(i);
		if (!name || !model.sprites.count(name)) { icons.push_back(nullptr); continue; }
		const auto& sprite = model.sprites.at(name);
		icons.push_back({rect(sprite.src), rect(sprite.dest), sprite.svg_shape, name});
	}
	const auto& ink = model.ink_color;
	return {"model", 1, model.model_name, rect(face.src), rect(face.dest), keys,
		core.width, core.height, rect(pixel.src), rect(pixel.dest), icons,
		!model.board_path.empty(), defs, {ink.r,ink.g,ink.b}, {{"subscriptions",true},{"buzzer",core.buzzer != nullptr}}};
}

using Bytes = std::vector<uint8_t>;
// Private worker link: normal messages start with a MessagePack array header.
// Prefix directed replies with a channel, stripped before browser delivery.
constexpr char directed = 'D', stream = 'S';
struct Worker {
	httplib::ws::WebSocketClient link;
	std::mutex mutex;
	std::deque<Json> queue;
	explicit Worker(const std::string& endpoint) : link("ws://127.0.0.1:" + endpoint) {}

	bool send(const Json& value) {
		auto bytes = Json::to_msgpack(value);
		return link.send(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	bool sendUpdate(uint64_t channel, uint8_t id, const Json& value) {
		std::string packet(1,stream);
		packet.append(reinterpret_cast<const char*>(&channel),sizeof(channel));
		packet.push_back(static_cast<char>(id));
		auto data=Json::to_msgpack(value);
		packet.append(reinterpret_cast<const char*>(data.data()),data.size());
		return link.send(packet.data(),packet.size());
	}

	bool debug(NativeSession& core, const Json& cmd) {
		const auto& op = cmd[2];
		std::string error;
		Json data;
		if (op=="tool") {
			try { data=core.request(cmd); }
			catch (const std::exception&) { error="invalid"; }
		}
		else if (op != "read" && !core.paused()) error = "running";
		else if (op == "step" && !core.debugger.step()) error = "idle";
		else if (op == "write" && !core.debugger.write(cmd[3],cmd[4])) error = "invalid";
		if (error.empty() && (op=="step" || op=="write")) core.tools.changed(op=="step"?"step":"");
		const auto state = op=="tool" ? CpuSnapshot{} : core.debugger.snapshot();
		Json regs = Json::array();
		for (const auto& r : state.registers) regs.push_back({r.name,r.value,r.mask});
		Json response={"debug",cmd[1],error,core.paused(),state.architecture,regs};
		if (op=="tool") response.push_back(std::move(data));
		auto reply=Json::to_msgpack(response);
		const uint64_t channel = cmd.back();
		std::string packet(1,directed);
		packet.append(reinterpret_cast<const char*>(&channel),sizeof(channel));
		packet.append(reinterpret_cast<const char*>(reply.data()),reply.size());
		return link.send(packet.data(),packet.size());
	}

	void receive() {
		std::string raw;
		while (link.read(raw) == httplib::ws::Binary) {
			auto cmd = Json::from_msgpack(raw, true, false);
			if (!cmd.is_array() || cmd.empty() || cmd[0] == "stop") break;
			std::lock_guard lock(mutex);
			if (queue.size() > 1024) break;
			queue.push_back(std::move(cmd));
		}
		stopping = true;
	}

	int run() {
		link.set_tcp_nodelay(true);
		std::string path, error;
		if (!link.connect() || link.read(path) != httplib::ws::Binary) return 1;
		ModelInfo model{};
		if (!LoadModelInfoFromFolder(path, model, nullptr, &error)) throw std::runtime_error(error);
		NativeSession core(model, path);
		if (!send(describe(model, core))) return 1;
		auto descriptor = FindHardwareDescriptor(model.hardware_id);
		if (!descriptor) return 1;
		const auto interval = descriptor->timer_interval_ms;
		const auto minHold = std::max(2 * interval, descriptor->minimum_press_ms);
		std::thread input([this] { receive(); });
		Bytes pixels, icons;
		bool paused = false;
		uint64_t seq = 0, lcdTick = 0, settleUntil = 0, resetId = 0;
		Subscriptions subscriptions;
		std::set<int> held;
		std::array<uint64_t,256> releaseAfter{};
		std::deque<Json> pending;
		uint64_t nextStroke = 0;
		while (!stopping) {
			{
				std::lock_guard lock(mutex);
				if (pending.size() + queue.size() > 1024) break;
				while (!queue.empty()) {
					pending.push_back(std::move(queue.front()));
					queue.pop_front();
				}
			}
			const auto now = casioemu::platform::Milliseconds();
			auto version=core.tools.version();
			auto wasPaused=core.paused();
			core.pump(now);
			if (!wasPaused && core.paused()) core.tools.stopped();
			bool changed = version!=core.tools.version();
			while (!pending.empty()) {
				const auto& c = pending.front();
				if (c[0]=="subscribe" || c[0]=="unsubscribe" || c[0]=="detach") {
					if(c[0]=="detach") core.devices.detach(c.back().get<uint64_t>());
					subscriptions.configure(c);
					pending.pop_front();
					continue;
				}
				if (c[0] == "debug") {
					if (!debug(core,c)) stopping = true;
					if(core.restored){
						core.restored=false;
						held.clear();
						releaseAfter.fill(0);
						nextStroke=0;
						++resetId;
					}
					if (version!=core.tools.version()) changed = true;
					pending.pop_front();
					continue;
				}
				if (c[0] == "key") {
					int code = c[1];
					// Give the firmware a scan of short taps and the gap between
					// separate strokes. Overlapping downs form a chord immediately.
					if (c[2].get<bool>()) {
						if (held.empty() && now < nextStroke) break;
						held.insert(code);
						releaseAfter[code] = now + minHold;
					} else {
						if (now < releaseAfter[code]) break;
						held.erase(code);
						if (held.empty()) nextStroke = now + interval + 2;
					}
					core.key(uint8_t(code), c[2]);
				} else if (c[0] == "pause") core.pause(c[1]);
				else if (c[0] == "reset") {
					core.reset();
					held.clear();
					++resetId;
				}
				pending.pop_front();
				changed = true;
			}
			core.tools.finishBatch();
			const auto tick = now*60/1000;
			// LCD response can still settle after a pause or single step.
			if (changed) settleUntil=now+500;
			if (!seq || changed || (tick!=lcdTick && (!core.paused() || now<settleUntil))) {
				lcdTick = tick;
				core.capture();
				if (changed || pixels != core.pixels || icons != core.status || paused != core.paused()) {
					pixels = core.pixels;
					icons = core.status;
					paused = core.paused();
					if (!send({"frame", ++seq, paused, Json::binary(pixels), Json::binary(icons), held, resetId, core.tools.version()})) break;
				}
			}
			if (!subscriptions.publish(core,now,version!=core.tools.version(),
				[this](auto channel,auto id,const Json& update){ return sendUpdate(channel,id,update); })) break;
			casioemu::platform::SleepMs(1);
		}
		link.close();
		input.join();
		return 0;
	}
};

// One connection to an isolated native worker per model directory. Each browser
// holds its own keys. Only first-down and last-up reach the emulated matrix.
struct Instance {
	std::mutex mutex;
	std::condition_variable changed;
	Socket* worker = nullptr; // valid only under mutex during attach()
	std::string ticket;
	std::string hello;
	std::shared_ptr<const std::string> latest;
	struct Replies {
		std::deque<std::string> packets;
		std::map<uint8_t,std::string> updates; // Only the latest unsent snapshot per slot.
		size_t outstanding = 0;
	};
	uint64_t nextChannel = 0;
	std::map<uint64_t,Replies> channels;
	std::map<int, int> owners;
	uint64_t generation = 0;
	std::set<int> validKeys;
	bool closing = false, exited = false;

	void stop() {
		std::lock_guard lock(mutex);
		if (worker && !closing) {
			auto bytes = Json::to_msgpack({"stop"});
			worker->send(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		}
		closing = true;
		changed.notify_all();
	}

	void attach(Socket& ws, const std::string& token, const std::string& path) {
		{
			std::lock_guard lock(mutex);
			if (closing || ticket != token || worker) return;
			ticket.clear();
			if (!ws.send(path.data(), path.size())) return;
			worker = &ws;
		}
		std::string raw;
		while (ws.read(raw) == httplib::ws::Binary) {
			std::lock_guard lock(mutex);
			if (hello.empty()) hello = std::move(raw);
			else if (raw.size()>1+sizeof(uint64_t) && (raw.front()==directed || raw.front()==stream)) {
				uint64_t channel;
				std::memcpy(&channel,raw.data()+1,sizeof(channel));
				auto it = channels.find(channel);
				if (it == channels.end()) continue;
				if (raw.front()==stream) {
					const auto id=static_cast<uint8_t>(raw[1+sizeof(channel)]);
					it->second.updates[id]=raw.substr(2+sizeof(channel));
				} else it->second.packets.emplace_back(raw.substr(1+sizeof(channel)));
			}
			else latest = std::make_shared<const std::string>(std::move(raw));
			changed.notify_all();
		}
		std::lock_guard lock(mutex);
		worker = nullptr;
		closing = true;
		changed.notify_all();
	}

	void forward(const Json& msg) {
		if (!worker || closing) return;
		auto bytes = Json::to_msgpack(msg);
		worker->send(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	void key(std::set<int>& held, int code, bool down) {
		if (!validKeys.count(code)) return;
		if (down) {
			if (!held.insert(code).second || ++owners[code] > 1) return;
		} else if (!held.erase(code) || --owners[code] > 0) return;
		forward({"key",code,down});
	}

	void client(Socket& ws) {
		{
			std::unique_lock lock(mutex);
			changed.wait_for(lock, 12s, [&] { return closing || !hello.empty(); });
			if (closing || hello.empty()) return;
		}
		if (!ws.send(hello.data(), hello.size())) return;
		std::set<int> held;
		uint64_t seen = 0;
		bool done = false;
		std::unique_lock registration(mutex);
		const auto channel = ++nextChannel;
		auto& replies = channels[channel];
		registration.unlock();
		std::thread writer([&] {
			std::shared_ptr<const std::string> sent;
			for (;;) {
				std::unique_lock lock(mutex);
				changed.wait(lock, [&] { return done || closing || latest != sent || !replies.packets.empty() || !replies.updates.empty(); });
				if (done) return;
				if (closing) {
					lock.unlock();
					ws.close();
					return;
				}
				// Never hold the instance lock during browser I/O. Drain one
				// bounded batch so replies, display and streams all make progress.
				std::deque<std::string> packets;
				packets.swap(replies.packets);
				replies.outstanding-=packets.size();
				const bool display=sent!=latest;
				sent=latest;
				std::map<uint8_t,std::string> updates;
				updates.swap(replies.updates);
				lock.unlock();
				for (const auto& reply:packets)
					if (!ws.send(reply.data(),reply.size())) return;
				if (display && !ws.send(sent->data(),sent->size())) return;
				for (const auto& [id,update]:updates)
					if (!ws.send(update.data(),update.size())) return;
			}
		});
		std::string raw;
		while (ws.read(raw) == httplib::ws::Binary) {
			if (raw.size() > 256*1024+128) break;
			const auto msg = Json::from_msgpack(raw, true, false);
			if (!msg.is_array() || msg.empty()) break;
			const bool largeTool = msg.size()>=5 && msg[0]=="debug" && msg[2]=="tool" &&
				((msg[3]=="snapshotChunk" && msg.size()==6 && msg[5].is_binary()) ||
				 (msg[3]=="snapshotSave" && msg.size()==6 && msg[5].is_string() && raw.size()<=1024) ||
				 (msg[3]=="ropInject" && msg.size()==6 && msg[5].is_binary()) ||
				 (msg[3]=="ropLoad" && msg.size()==5 && msg[4].is_binary()) ||
				 (msg[3]=="ropCustomLoad" && msg.size()==5 && msg[4].is_string()) ||
					 (msg[3]=="ropCompilerCompile" && (msg.size()==5 || msg.size()==6) && msg[4].is_string() &&
						(msg.size()==5 || (msg[5].is_number_unsigned() && msg[5]<=0xffffff))) ||
					 (msg[3]=="ropCompilerDatabaseLoad" && msg.size()==5 && msg[4].is_string()) ||
					 (msg[3]=="ropCompilerDatabaseLoadNamed" && msg.size()==6 && msg[4].is_string() && msg[5].is_string()));
			if(raw.size()>128 && !largeTool) break;
			std::lock_guard lock(mutex);
			if (closing) break;
			if (seen != generation) {
				held.clear();
				seen = generation;
			}
			if (msg[0] == "key" && msg.size() == 3 && msg[1].is_number_unsigned() &&
				msg[1] <= 255 && msg[2].is_boolean()) key(held, msg[1], msg[2]);
			else if (msg[0] == "release" && msg.size() == 1)
				while (!held.empty()) key(held, *held.begin(), false);
			else if (((msg[0]=="subscribe" && msg.size()>=5 && msg.size()<=8 &&
				msg[2].is_number_unsigned() && msg[2]<=UINT32_MAX &&
				msg[3].is_number_unsigned() && msg[3]>=1 && msg[3]<=60 && msg[4].is_string()) ||
				(msg[0]=="unsubscribe" && msg.size()==2)) &&
				msg[1].is_number_unsigned() && msg[1]<Subscriptions::slots) {
				replies.updates.erase(msg[1].get<uint8_t>());
				auto command=msg;
				command.push_back(channel);
				forward(command);
			}
			else if (msg[0] == "debug" && msg.size() >= 3 && msg[1].is_number_unsigned() &&
				msg[1] <= UINT32_MAX && ((msg.size()>=4 && msg[2]=="tool" && msg[3].is_string()) || (msg.size()==3 && (msg[2]=="read" || msg[2]=="step")) ||
				(msg.size()==5 && msg[2]=="write" && msg[3].is_string() &&
				msg[4].is_number_unsigned() && msg[4]<=UINT32_MAX))) {
				if (replies.outstanding >= 32) break;
				++replies.outstanding;
				auto command = msg;
				command.push_back(channel);
				forward(command);
			}
			else if (msg[0] == "pause" && msg.size() == 2 && msg[1].is_boolean()) forward(msg);
			else if (msg[0] == "reset" && msg.size() == 1) {
				owners.clear();
				++generation;
				forward(msg);
			}
			else break;
		}
		{
			std::lock_guard lock(mutex);
			if (seen == generation)
				while (!held.empty()) key(held, *held.begin(), false);
			forward({"detach",channel});
			done = true;
		}
		changed.notify_all();
		writer.join();
		std::lock_guard lock(mutex);
		channels.erase(channel);
	}
};

struct Entry {
	fs::path folder, image;
	Json info;
	std::set<int> keys;
	std::mutex mutex;
	std::shared_ptr<Instance> current;

	std::shared_ptr<Instance> get() {
		std::lock_guard lock(mutex);
		return current;
	}

	std::shared_ptr<Instance> start(const char* executable, const std::string& endpoint) {
		std::lock_guard lock(mutex);
		if (current) {
			std::lock_guard stateLock(current->mutex);
			if (!current->exited) return current;
		}
		auto instance = std::make_shared<Instance>();
		instance->validKeys = keys;
		std::random_device random;
		for (int i = 0; i < 4; ++i) instance->ticket += std::to_string(random());
		if (!LaunchCore(executable, endpoint + instance->ticket, [instance] {
			std::lock_guard lock(instance->mutex);
			instance->closing = instance->exited = true;
			instance->changed.notify_all();
		})) return {};
		return current = instance;
	}
};

struct Catalog {
	std::map<std::string, std::unique_ptr<Entry>> entries;
	std::string selected;
	void add(const fs::path& folder, bool initial) {
		ModelInfo m{};
		std::string error;
		if (!LoadModelInfoFromFolder(folder, m, nullptr, &error) ||
			!m.sprites.count("rsd_interface") || (!m.sprites.count("rsd_pixel") && m.hardware_id != HW_SOLARII) ||
			!fs::is_regular_file(folder/m.rom_path) || !fs::is_regular_file(folder/m.interface_path) ||
			(!m.flash_path.empty() && !fs::is_regular_file(folder/m.flash_path))) {
			if (initial) throw std::runtime_error("Cannot load model: " + error);
			return;
		}
		auto& face = m.sprites.at("rsd_interface");
		auto entry = std::make_unique<Entry>();
		entry->folder = fs::canonical(folder);
		entry->image = entry->folder/m.interface_path;
		// Stable across directory scans. Never accept a client-supplied path.
		uint64_t hash = 14695981039346656037ull;
		for (unsigned char c : entry->folder.string()) hash = (hash ^ c) * 1099511628211ull;
		const auto id = std::to_string(hash);
		auto filename = folder.filename().u8string();
		entry->info = {{"id",id},{"name",m.model_name},{"folder",std::string(filename.begin(),filename.end())},
			{"width",face.dest.w},{"height",face.dest.h},{"source",rect(face.src)},
			{"board",!m.board_path.empty()},{"hardware",m.hardware_id},{"real",m.real_hardware}};
		for (const auto& button : m.buttons) entry->keys.insert(button.kiko);
		entries[id] = std::move(entry);
		if (initial) selected = id;
	}

	Entry* find(const std::string& id) const {
		auto it = entries.find(id.empty() ? selected : id);
		return it == entries.end() ? nullptr : it->second.get();
	}

	Json list() {
		Json items = Json::array();
		for (auto& [id, entry] : entries) {
			auto info = entry->info;
			info["state"] = "off";
			if (auto instance = entry->get()) {
				std::lock_guard lock(instance->mutex);
				if (!instance->exited) info["state"] = instance->closing ? "closing" :
					instance->latest ? "running" : "starting";
			}
			items.push_back(std::move(info));
		}
		return {{"models",items},{"selected",selected}};
	}
};
}

int RunWebServer(const std::map<std::string, std::string>& args, const char* executable) try {
	if (args.count("worker")) return Worker(args.at("worker")).run();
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
	if (fs::is_directory(models)) {
		for (const auto& file : fs::directory_iterator(models)) {
			if (!file.is_directory()) continue;
			try { catalog.add(file.path(), false); }
			catch (const std::exception& e) { fprintf(stderr, "Skipping model: %s\n", e.what()); }
		}
	}
	if (args.count("model")) catalog.add(args.at("model"), true);

	httplib::Server server;
	server.new_task_queue = [] { return new httplib::ThreadPool(8, 128); };
	if (!server.set_mount_point("/", root)) throw std::runtime_error("Cannot mount " + root);
	server.Get("/(emu|debugger)/?", [&](const httplib::Request&, httplib::Response& res) {
		res.set_file_content((fs::path(root)/"index.html").string());
	});
	server.Get("/api/models", [&](const httplib::Request&, httplib::Response& res) {
		res.set_header("Cache-Control","no-store");
		res.set_content(catalog.list().dump(-1, ' ', false, Json::error_handler_t::replace), "application/json");
	});
	auto start = [&](const std::string& id) {
		auto entry = catalog.find(id);
		return entry ? entry->start(executable, portText + "/worker/" + id + "/") : nullptr;
	};
	server.Post("/api/instances/([0-9]+)", [&](const httplib::Request& req, httplib::Response& res) {
		auto instance = start(req.matches[1].str());
		if (!instance) { res.status = 404; return; }
		std::unique_lock lock(instance->mutex);
		instance->changed.wait_for(lock, 12s, [&] { return instance->closing || instance->latest; });
		res.status = instance->closing || !instance->latest ? 503 : 204;
	});
	server.Delete("/api/instances/([0-9]+)", [&](const httplib::Request& req, httplib::Response& res) {
		auto entry = catalog.find(req.matches[1].str());
		if (!entry) { res.status = 404; return; }
		if (auto instance = entry->get()) {
			instance->stop();
			std::unique_lock lock(instance->mutex);
			instance->changed.wait_for(lock, 3s, [&] { return instance->exited; });
		}
		res.status = 204;
	});
	server.Get("/panel", [&](const httplib::Request& req, httplib::Response& res) {
		auto entry = catalog.find(req.get_param_value("id"));
		if (!entry) { res.status = 404; return; }
		res.set_header("Cache-Control","no-store");
		res.set_file_content(entry->image.string());
	});
	server.WebSocket("/worker/([0-9]+)/([0-9]+)", [&](const httplib::Request& req, Socket& ws) {
		if (auto entry = catalog.find(req.matches[1].str()))
			if (auto instance = entry->get()) instance->attach(ws, req.matches[2].str(), entry->folder.string());
	});
	server.WebSocket("/ws", [&](const httplib::Request& req, Socket& ws) {
		if (auto entry = catalog.find(req.get_param_value("id")))
			if (auto instance = entry->get()) instance->client(ws);
	});
	server.set_tcp_nodelay(true);
	if (!server.bind_to_port("127.0.0.1", port)) throw std::runtime_error("Cannot bind local port");
	std::signal(SIGINT, stopServer);
	std::signal(SIGTERM, stopServer);
	std::thread network([&] {
		server.listen_after_bind();
		stopping = true;
	});
	printf("CasioEmu http://127.0.0.1:%d/ (%zu models)\n", port, catalog.entries.size());
	fflush(stdout);
	if (!catalog.selected.empty()) start(catalog.selected);
	while (!stopping) casioemu::platform::SleepMs(100);
	for (auto& [id, entry] : catalog.entries)
		if (auto instance = entry->get()) instance->stop();
	server.stop();
	network.join();
	return 0;
} catch (const std::exception& error) {
	fprintf(stderr, "Headless startup failed: %s\n", error.what());
	return 1;
}
