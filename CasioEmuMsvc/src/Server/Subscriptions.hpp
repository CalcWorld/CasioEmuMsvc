#pragma once
#include "API/NativeSession.hpp"
#include <map>
#include "Protocol.hpp"


namespace casioemu {
// Owned and serviced only by the worker thread, between CPU batches.
class Subscriptions {
	using J = nlohmann::json;
	using Key = std::pair<uint64_t, uint8_t>; // connection, slot
	struct Stream {
		uint32_t generation;
		unsigned hz;
		J query;
		uint64_t tick = 0, revision = 0;
		J last;
	};
	std::map<Key, Stream> streams;

	template<class Plugins>
	static J sample(NativeSession& core, Plugins& plugins, const J& query, uint64_t now,DebugSample& snapshot) {
		const auto& name = query.at(3);
		if (name=="plugin" && query.size()==7 && query[4].is_string() && query[5].is_string()) {
			// A plugin callback may use its existing host operations.
			snapshot.invalidate();
			return plugins.sample(query[4],query[5],now);
		}
		if (name == "buzzer" && query.size()==5 && core.buzzer) {
			const auto pulse = core.buzzer->tone(now);
			// Compare absolute deadlines, so one-shots do not produce a stream of countdown packets.
			return J::array({BuzzerState::sampleRate, pulse.period, pulse.high,
				pulse.tempo, pulse.audible, pulse.deadline});
		}
		if (name == "cpu" && query.size()==5) {
			const auto state = core.debugger.snapshot(&snapshot);
			return {{"architecture",state.architecture},{"paused",core.paused()},
				{"registers",server::wire::registerRows(state.registers)}};
		}
		if(query.size()==5 && (name=="hardware" || name=="snapshots" || name=="qr" || name=="rop" || name=="ropCompiler"))
			return core.request(query);
		if (name == "position" && query.size()==5) return core.tools.position();
		// Never accept arbitrary commands (especially writes) as periodic reads.
		if (name == "memory" && query.size()==8 && query[4].is_string() &&
			query[6].is_number_unsigned() && query[6]>0) {
			auto result = core.tools.request(query);
			// A changing PC must not cause an unchanged window to be retransmitted.
			result.erase("pc");
			result.erase("lr");
			return result;
		}
		if (query.size()==5 && name=="watch")return core.tools.request(query,&snapshot);
		if ((query.size()==5 && (name=="points" || name=="locks" || name=="variables")) ||
			(query.size()==7 && (name=="calls" || name=="files" || name=="bitmap")) ||
			(query.size()==6 && name=="trace"))
			return core.tools.request(query);
		throw std::invalid_argument("invalid stream");
	}

public:
	static constexpr unsigned slots = server::wire::slots;
	void configure(const J& cmd) {
		const uint64_t channel = cmd.back();
		if (cmd[0]==server::wire::detach) {
			streams.erase(streams.lower_bound({channel,0}),streams.upper_bound({channel,slots-1}));
			return;
		}
		const Key key{channel,cmd[1].get<uint8_t>()};
		if (cmd[0]==server::wire::unsubscribe) {
			streams.erase(key);
			return;
		}
		// Internal tool requests include a trailing channel field.
		J query = {server::wire::debug,0,"tool"};
		for (size_t i=4;i<cmd.size()-1;++i) query.push_back(cmd[i]);
		query.push_back(0);
		streams.insert_or_assign(key,Stream{cmd[2].get<uint32_t>(),cmd[3].get<unsigned>(),std::move(query)});
	}

	template<class Plugins,class Send>
	bool publish(NativeSession& core, Plugins& plugins, uint64_t now, Send send) {
		// Align sampling ticks across clients. A stall skips missed ticks.
		std::map<J,J> samples;
		DebugSample snapshot(core.emulator().chipset);
		const bool paused=core.paused();
		for (auto it=streams.begin();it!=streams.end();) {
			const auto [channel,id] = it->first;
			auto& s = it->second;
			const auto tick = now*s.hz/1000;
			const auto& name=s.query[3];
			const bool independent=name=="snapshots" || name=="ropCompiler";
			const auto revision=name=="plugin" ? 0 : name=="snapshots" ? core.snapshotRevision :
				name=="ropCompiler" ? core.compilerRevision : core.tools.version();
			const bool periodic=!independent && name!="hardware" && !(name=="memory" && s.query[4]=="Rom") &&
				(!paused || name=="plugin" || name=="qr" || name=="rop" || name=="buzzer");
			if (!s.last.is_null() && revision==s.revision && (!periodic || tick==s.tick)) {
				++it;
				continue;
			}
			s.revision=revision;
			s.tick = tick;
			auto [entry,fresh] = samples.try_emplace(s.query);
			if (fresh) {
				try { entry->second=sample(core,plugins,s.query,now,snapshot); }
				catch (const std::exception&) { entry->second=nullptr; }
			}
			const auto& data=entry->second;
			if (data.is_null() || data!=s.last) {
				J update=server::wire::streamUpdate(id,s.generation,core.tools.version(),data);
				if (s.query[3]=="buzzer" && data.is_array()) {
					const auto end = data[5].get<uint64_t>();
					update[5][5] = end > now ? end - now : 0;
				}
				if (!send(channel,id,update)) return false;
				if (data.is_null() || (name=="plugin" && data.contains("$error"))) { it=streams.erase(it); continue; }
				s.last=data;
			}
			++it;
		}
		return true;
	}
};
}
