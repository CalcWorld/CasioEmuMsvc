#pragma once
#include "Core/DebugEvents.hpp"
#include "Chipset/CPU.hpp"
#include "../../../McpPlugin/json.hpp"
#include <map>
#include <optional>

namespace casioemu {
// Headless workers each own one CPU and one set of hook slots. The recorder
// lives with the session, independently of which clients are viewing it.
class CallRecorder {
	using J = nlohmann::json;
	struct Call { uint32_t lr, args; std::string stack; };
	std::map<uint32_t,std::vector<Call>> calls;
	std::vector<uint32_t> functions;
	std::optional<uint32_t> caller,callee;
	uint64_t epoch=0;
	size_t total=0,bytes=0;
	bool active=false,full=false;

	bool matches(const FunctionEventArgs& e) const {
		return active && (!caller || *caller==e.lr) && (!callee || *callee==e.pc);
	}
	void append(const FunctionEventArgs& e,uint32_t args,const std::string& stack) {
		if (total>=65536 || bytes+stack.size()>32*1024*1024) {
			active=false;
			full=true;
			return;
		}
		auto& list=calls[e.pc];
		if (list.empty()) functions.push_back(e.pc);
		list.push_back({e.lr,args,stack});
		bytes+=stack.size();
		++total;
	}
public:
	~CallRecorder() { stop(); }
	void stop() {
		active=false;
		on_call_function={};
		on_eps_call_function={};
		on_t4x_call_function={};
	}
	void clear() {
		++epoch;
		calls.clear();
		functions.clear();
		total=bytes=0;
		full=false;
	}
	void start(std::optional<uint32_t> from,std::optional<uint32_t> to) {
		clear();
		caller=from;
		callee=to;
		active=true;
		on_call_function=[this](CPU& cpu,const FunctionEventArgs& e){
			if (!matches(e)) return;
			uint32_t args=0;
			for (unsigned i=0;i<4;++i) args|=uint32_t(cpu.reg_r[i].raw)<<(8*i);
			append(e,args,cpu.GetBacktrace());
		};
		on_eps_call_function=on_t4x_call_function=[this](const StandaloneFunctionEventArgs& e){
			if (matches(e.function)) append(e.function,e.accumulator,e.backtrace);
		};
	}
	void finishBatch() {
		// Never destroy an executing std::function inside its own callback.
		if (full && on_call_function) stop();
	}
	J page(std::optional<uint32_t> pc,size_t offset) const {
		J rows=J::array();
		const auto found=pc?calls.find(*pc):calls.end();
		const auto count=!pc?functions.size():found==calls.end()?0:found->second.size();
		for (size_t i=offset;i<count && i<offset+256;++i) {
			if (pc) {
				auto& c=found->second[i];
				rows.push_back({c.lr,c.args});
			} else {
				auto addr=functions[i];
				rows.push_back({addr,calls.at(addr).size()});
			}
		}
		return {{"epoch",epoch},{"active",active},{"full",full},{"total",total},{"count",count},
			{"caller",caller?J(*caller):J(nullptr)},{"callee",callee?J(*callee):J(nullptr)},{"rows",std::move(rows)}};
	}
	J stack(uint64_t expected,uint32_t pc,size_t index) const {
		if (expected!=epoch) throw std::invalid_argument("expired call");
		return calls.at(pc).at(index).stack;
	}
};
}
