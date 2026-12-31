#pragma once
#include "Protocol.hpp"
#include "WorkerPipe.hpp"
#include <thread>
#include <functional>
#include "Transport/Transport.hpp"
#include <chrono>
#include <filesystem>
#include <deque>
#include <condition_variable>

namespace casioemu::server {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

// One connection to an isolated native worker per model directory. Each browser
// holds its own keys. Only first-down and last-up reach the emulated matrix.
struct Instance : std::enable_shared_from_this<Instance> {
	fs::path panel;
	Json presentation; // Immutable launch-time layout and asset identity.
	const std::time_t startedAt=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
	std::mutex mutex;
	std::condition_variable changed;
	WorkerPipe pipe;
	std::deque<std::string> commands;
	std::string hello;
	Json pluginFailures;
	std::shared_ptr<const std::string> latest;
	struct Replies {
		std::deque<std::string> packets;
		std::map<uint8_t,std::string> updates; // Only the latest unsent snapshot per slot.
		size_t outstanding = 0;
		std::set<int> held;
		uint64_t seen=0;
		bool described=false;
		net::Packet sent;
		unsigned nextLive=0; // Round-robin: LCD (0), subscription slots (1..slots).
		net::Wake wake;
	};
	uint64_t nextChannel = 0;
	std::map<uint64_t,Replies> channels;
	std::map<int, int> owners;
	uint64_t generation = 0;
	std::set<int> validKeys,pluginKeys;
	bool tiKeyboard=false;
	struct LcdFrame {
		std::chrono::steady_clock::time_point time;
		net::Packet packet;
	};
	std::vector<LcdFrame> recording;
	size_t recordedBytes=0;
	bool recordingFull=false;
	void recordFrame() {
		if(recordingFull) return;
		if (recordedBytes+latest->size()>32*1024*1024 || recording.size()>=3600) {
			recordingFull=true;
			return;
		}
		recording.push_back({std::chrono::steady_clock::now(),latest});
		recordedBytes+=latest->size();
	}
	bool closing = false, exited = false, restarting = false;
#ifdef __ANDROID__
    bool foreground=true;
#endif
	std::function<void()> cancelProcess;

	void notifyClients() {
		for(auto& [_,client]:channels) client.wake();
	}
	void stop() {
		std::lock_guard lock(mutex);
		stopLocked();
	}
	void stopLocked() {
		if (!closing) forward({wire::stop});
		closing = true;
		notifyClients();
		changed.notify_all();
	}

	// Pipe I/O never blocks the browser event loop or holds the state lock.
	void writeCommands(std::string initial) {
		bool ok=pipe.send(initial.data(),initial.size());
		std::string().swap(initial);
		while(ok) {
			std::unique_lock lock(mutex);
			changed.wait(lock,[&]{return closing || !commands.empty();});
			if(commands.empty()) break;
			auto data=std::move(commands.front());
			commands.pop_front();
			lock.unlock();
			ok=pipe.send(data.data(),data.size());
		}
		pipe.output.close();
	}
	void receive() {
		std::string raw;
		while (pipe.read(raw)) {
			std::lock_guard lock(mutex);
			if (hello.empty()) hello = std::move(raw);
			else if (!raw.empty() && raw.front()==wire::pluginStatus) {
				pluginFailures=Json::parse(raw.begin()+1,raw.end(),nullptr,false);
				continue;
			}
			else if (raw.size()>1+sizeof(uint64_t) && (raw.front()==wire::directed || raw.front()==wire::stream)) {
				uint64_t channel;
				std::memcpy(&channel,raw.data()+1,sizeof(channel));
				auto it = channels.find(channel);
				if (it == channels.end()) continue;
				if (raw.front()==wire::stream) {
					const auto id=static_cast<uint8_t>(raw[1+sizeof(channel)]);
					it->second.updates[id]=raw.substr(2+sizeof(channel));
				} else it->second.packets.emplace_back(raw.substr(1+sizeof(channel)));
				it->second.wake();
				continue;
			}
			else {
				const bool first=!latest;
				latest = std::make_shared<const std::string>(std::move(raw));
				if (!recording.empty()) recordFrame();
				if(first) changed.notify_all();
			}
			notifyClients();
		}
		std::lock_guard lock(mutex);
		pipe.input.close();
		closing = true;
		notifyClients();
		changed.notify_all();
	}

	void forward(const Json& msg) {
		if (closing) return;
		if(commands.size()>=1024) {
			closing=true;
			notifyClients();
			changed.notify_all();
			return;
		}
		auto bytes = Json::to_msgpack(msg);
		commands.emplace_back(reinterpret_cast<const char*>(bytes.data()),bytes.size());
		changed.notify_all();
	}

	void key(std::set<int>& held, int code, bool down) {
#ifdef __ANDROID__
        if(!foreground)return;
#endif
        if (!validKeys.count(code)) return;
		if (down) {
			if (!held.insert(code).second || ++owners[code] > 1) return;
		} else if (!held.erase(code) || --owners[code] > 0) return;
		forward({wire::key,code,down});
	}

	bool message(uint64_t channel,std::string_view raw) {
		if (raw.size() > wire::maxPacketBytes) return false;
		const auto msg = Json::from_msgpack(raw.begin(),raw.end(),true,false);
		if (!wire::validSize(msg,raw.size())) return false;
		std::lock_guard lock(mutex);
		if (closing) return false;
		auto& replies=channels.at(channel);
		auto& held=replies.held;
		auto& seen=replies.seen;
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
			if (replies.outstanding >= wire::maxPending) return false;
			++replies.outstanding;
			auto command = msg;
			command.push_back(channel);
			forward(command);
		}
		else if (msg[0] == wire::pause && msg.size() == 2 && msg[1].is_boolean()) forward(msg);
		else if (msg[0] == wire::reset && msg.size() == 1) {
			pluginKeys.clear(); owners.clear();
			++generation;
			forward(msg);
		}

		else return false;
		return true;
	}

	net::Packet next(uint64_t channel) {
		std::lock_guard lock(mutex);
		auto& r=channels.at(channel);
		if(closing) return std::make_shared<const std::string>();
		if(!r.described) {
			if(hello.empty()) return {};
			r.described=true;
			return std::make_shared<const std::string>(hello);
		}
		if(!r.packets.empty()) {
			auto data=std::make_shared<const std::string>(std::move(r.packets.front()));
			r.packets.pop_front();
			--r.outstanding;
			return data;
		}
		// Each live source keeps its latest value, not a queue. A continually
		// refreshed LCD (or low-numbered slot) must not consume every credit.
		// Keep a cursor per connection and skip sources with no new snapshot.
		auto update=r.nextLive ? r.updates.lower_bound(uint8_t(r.nextLive-1)) : r.updates.end();
		if(update==r.updates.end()) {
			if(r.sent!=latest) {
				r.nextLive=1;
				return r.sent=latest;
			}
			update=r.updates.begin();
		}
		if(update==r.updates.end()) return {};
		r.nextLive=(unsigned(update->first)+2)%(wire::slots+1);
		auto item=r.updates.extract(update);
		return std::make_shared<const std::string>(std::move(item.mapped()));
	}

	void detach(uint64_t channel) {
		std::lock_guard lock(mutex);
		auto& r=channels.at(channel);
		if(r.seen==generation)
			while(!r.held.empty()) key(r.held,*r.held.begin(),false);
		forward({wire::detach,channel});
		channels.erase(channel);
	}

	// A short-lived directed channel for service plugins. Wait for the worker
	// reply without subscribing to display frames or occupying the event loop.
	Json transact(const Json& command,uint64_t transfer=0) {
		std::condition_variable ready;
		std::unique_lock lock(mutex);
		if (closing) throw std::runtime_error("Instance closing");
		const auto id=transfer?transfer:++nextChannel;
		auto& channel=channels[id];
		channel.wake=[&]{ready.notify_one();};
		auto retire=[&] {
			// Snapshot transfers retain the worker channel across requests; their
			// Transfer guard detaches it. An ordinary RPC owns no such lifetime.
			if (channels.erase(id) && !transfer) forward({wire::detach,id});
		};
		try {
			if (command[0]==wire::pause || command[0]==wire::reset) {
				if (command[0]==wire::reset) { pluginKeys.clear(); owners.clear(); ++generation; }
				forward(command);
				forward({wire::debug,1,"read",id});
			} else {
				auto request=command;
				request.push_back(id);
				forward(request);
			}
			if (!ready.wait_for(lock,5s,[&]{return closing || !channel.packets.empty();}) || channel.packets.empty())
				throw std::runtime_error("No instance reply");
			auto result=Json::from_msgpack(channel.packets.front());
			retire();
			return result;
		} catch (...) {
			retire();
			throw;
		}
	}

	net::Session client(net::Wake wake) {
		std::lock_guard lock(mutex);
		if(closing) return {};
		auto self=shared_from_this();
		const auto id=++nextChannel;
		channels[id].wake=std::move(wake);
		return {
			[self,id](std::string_view raw){return self->message(id,raw);},
			[self,id]{return self->next(id);},
			[self,id]{self->detach(id);}
		};
	}
};
}
