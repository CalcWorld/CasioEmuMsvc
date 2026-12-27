#pragma once
#include "API/NativeSession.hpp"
#include "Protocol.hpp"

namespace casioemu::server {
// Commands include the owning connection as their last field.
template<class Plugins>
Json debugCommand(NativeSession& core, Plugins& plugins, const Json& cmd) {
	const auto& op = cmd[2];
	std::string error;
	Json data;
	if (op=="tool") {
		try {
			if (cmd[3]=="plugins" && cmd.size()==5) data=plugins.tabs();
			else if (cmd[3]=="plugin" && cmd.size()==7)
				data=plugins.action(cmd[4],Json::parse(cmd[5].get_ref<const std::string&>()));
			else data=core.request(cmd);
		}
		catch (const std::exception&) { error="invalid"; }
	}
	else if (op != "read" && !core.paused()) error = "running";
	else if (op == "step" && !core.step()) error = "idle";
	else if (op == "write" && !core.debugger.write(cmd[3],cmd[4])) error = "invalid";
	if (error.empty() && (op=="step" || op=="write")) core.tools.changed();
	const auto state = op=="tool" ? CpuSnapshot{} : core.debugger.snapshot();
	return wire::debugReply(cmd,error,core.paused(),state.architecture,
		wire::registerRows(state.registers),std::move(data));
}
}
