#pragma once
#include "Core/DebugEventBus.hpp"
#include "Chipset/CPU.hpp"
#include <array>
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

namespace casioemu {

// Owned with the debugger, independently of which browser/client materializes
// a page. Mutations/read copies are serialized at the machine safe point.
class CallRecorder {
public:
	struct Call { uint32_t pc, lr, xr0; std::string stack; };
	struct Group { uint32_t pc; size_t count; };
	struct Status {
		uint64_t epoch;
		bool active, full;
		size_t total;
		std::optional<uint32_t> caller, callee;
	};
private:
	DebugEventBus& events;
	std::map<uint32_t,std::vector<Call>> calls;
	std::vector<uint32_t> functions; // preserve web protocol's encounter order
	std::optional<uint32_t> caller, callee;
	uint64_t epoch=0;
	size_t total=0, bytes=0;
	bool active=false, full=false;
	std::array<DebugConnection,3> connections;

	bool matches(const FunctionEventArgs& e) const {
		return active && (!caller || *caller==e.lr) && (!callee || *callee==e.pc);
	}
	void append(const FunctionEventArgs& e,uint32_t args,const std::string& stack) {
		if (total>=65536 || bytes+stack.size()>32*1024*1024) {
			full=true;
			stop();
			return;
		}
		auto& list=calls[e.pc];
		if (list.empty()) functions.push_back(e.pc);
		list.push_back({e.pc,e.lr,args,stack});
		bytes+=stack.size();
		++total;
	}
public:
	explicit CallRecorder(DebugEventBus& events) : events(events) {}
	void stop() {
		active=false;
		for (auto& c:connections) c.Reset();
	}
	void clear() {
		++epoch;
		calls.clear();
		functions.clear();
		total=bytes=0;
		full=false;
	}
	void start(std::optional<uint32_t> from,std::optional<uint32_t> to) {
		stop();
		clear();
		caller=from;
		callee=to;
		active=true;
		connections[0]=events.call.Subscribe([this](CPU& cpu,const FunctionEventArgs& e) {
			if (!matches(e)) return;
			uint32_t args=0;
			for (unsigned i=0;i<4;++i) args|=uint32_t(cpu.reg_r[i].raw)<<(8*i);
			append(e,args,cpu.GetBacktrace());
		});
		auto standalone=[this](const StandaloneFunctionEventArgs& e) {
			if (matches(e.function)) append(e.function,e.accumulator,e.backtrace);
		};
		connections[1]=events.eps_call.Subscribe(standalone);
		connections[2]=events.t4x_call.Subscribe(standalone);
	}
	Status status() const {return {epoch,active,full,total,caller,callee};}
	size_t count(std::optional<uint32_t> pc) const {
		if (!pc) return functions.size();
		auto it=calls.find(*pc);
		return it==calls.end()?0:it->second.size();
	}
	Group group(size_t index) const {
		const auto pc=functions.at(index);
		return {pc,calls.at(pc).size()};
	}
	const Call& call(uint32_t pc,size_t index) const { return calls.at(pc).at(index); }
	std::vector<Call> list(uint32_t pc) const {
		auto it=calls.find(pc);
		return it==calls.end()?std::vector<Call>{}:it->second;
	}
	std::string stack(uint64_t expected,uint32_t pc,size_t index) const {
		if (expected!=epoch) throw std::invalid_argument("expired call");
		return call(pc,index).stack;
	}
};
} // namespace casioemu
