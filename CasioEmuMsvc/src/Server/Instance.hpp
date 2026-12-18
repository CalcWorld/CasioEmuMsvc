#pragma once
#include "Protocol.hpp"
#include "../../../McpPlugin/httplib.h"
#include <filesystem>
#include <deque>
#include <condition_variable>

namespace casioemu::server {
namespace fs = std::filesystem;
using Socket = httplib::ws::WebSocket;
using namespace std::chrono_literals;

// One connection to an isolated native worker per model directory. Each browser
// holds its own keys. Only first-down and last-up reach the emulated matrix.
struct Instance {
	fs::path panel; // Launch-time reference; editing a model does not replace it.
	Json presentation; // Immutable launch-time name and dimensions.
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
	std::function<void()> cancelProcess;

	void stop() {
		std::lock_guard lock(mutex);
		if (worker && !closing) {
			auto bytes = Json::to_msgpack({wire::stop});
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
			else if (raw.size()>1+sizeof(uint64_t) && (raw.front()==wire::directed || raw.front()==wire::stream)) {
				uint64_t channel;
				std::memcpy(&channel,raw.data()+1,sizeof(channel));
				auto it = channels.find(channel);
				if (it == channels.end()) continue;
				if (raw.front()==wire::stream) {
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
		forward({wire::key,code,down});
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
			if (raw.size() > wire::maxPacketBytes) break;
			const auto msg = Json::from_msgpack(raw, true, false);
			if (!wire::validSize(msg,raw.size())) break;
			std::lock_guard lock(mutex);
			if (closing) break;
			if (seen != generation) {
				held.clear();
				seen = generation;
			}
			if (msg[0] == wire::key && msg.size() == 3 && msg[1].is_number_unsigned() &&
				msg[1] <= 255 && msg[2].is_boolean()) key(held, msg[1], msg[2]);
			else if (msg[0] == wire::release && msg.size() == 1)
				while (!held.empty()) key(held, *held.begin(), false);
			else if (wire::isSubscription(msg)) {
				replies.updates.erase(msg[1].get<uint8_t>());
				auto command=msg;
				command.push_back(channel);
				forward(command);
			}
			else if (wire::isDebugRequest(msg)) {
				if (replies.outstanding >= wire::maxPending) break;
				++replies.outstanding;
				auto command = msg;
				command.push_back(channel);
				forward(command);
			}
			else if (msg[0] == wire::pause && msg.size() == 2 && msg[1].is_boolean()) forward(msg);
			else if (msg[0] == wire::reset && msg.size() == 1) {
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
			forward({wire::detach,channel});
			done = true;
		}
		changed.notify_all();
		writer.join();
		std::lock_guard lock(mutex);
		channels.erase(channel);
	}
};
}
