#pragma once
#include "ModelCatalog.hpp"
#include "PluginServices.hpp"

namespace casioemu::server {
struct InstanceManager {
	Catalog& catalog;
	const char* executable;
	InstanceSlots slots;

	std::shared_ptr<Instance> start(const std::string& id) {
		auto entry=catalog.find(id);
		return entry ? entry->start(executable,slots) : nullptr;
	}

	static bool ready(const std::shared_ptr<Instance>& instance, bool stopOnTimeout=false) {
		std::unique_lock lock(instance->mutex);
		// Only the launch owner may cancel a slow worker. Check and stop under
		// the same lock so a just-ready instance cannot be stopped by mistake.
		if (!instance->changed.wait_for(lock,12s,[&]{return instance->closing || instance->latest;}) && stopOnTimeout)
			instance->stopLocked();
		return !instance->closing && instance->latest;
	}

	void launchLocal(const std::string& id) {
		auto entry=catalog.find(id);
		if (!entry || entry->folder.empty()) throw ServiceError(Failure::missing,"not-found");
		bool created=false;
		auto instance=entry->start(executable,slots,&created);
		if (!instance) throw ServiceError(Failure::missing,"not-found");
		if (!ready(instance,created)) throw ServiceError(Failure::unavailable,"launch-failed");
	}

#ifdef CASIOEMU_SERVER_ONLINE
	void launchOnline(const std::string& id) {
		std::shared_ptr<Instance> instance;
		try { instance=start(id); }
		catch (...) { catalog.discardUnstarted(id); throw; }
		if (!instance) catalog.discardUnstarted(id);
		else if (ready(instance)) return;
		else {
			instance->stop();
			if (instance->cancelProcess) instance->cancelProcess();
		}
		throw ServiceError(Failure::unavailable,"launch-failed");
	}
#endif

	Json pluginRequest(const std::string& method,const Json& args,const CE_Stream* io,bool includeOnline=false) {
		if (method=="instances") return catalog.instances(includeOnline);
		if (method=="models") {
			Json result=Json::array();
			auto listing=catalog.list();
			for (const auto& item:listing.at("models"))
				result.push_back({{"id",item.at("id")},{"name",item.at("name")},{"state",item.at("state")}});
			return result;
		}
		if (method=="launch") {
			launchLocal(args.at("modelId"));
			return catalog.instances(includeOnline);
		}
		auto entry=catalog.find(args.at("instanceId"));
		auto instance=entry && (includeOnline || !entry->folder.empty())?entry->get():nullptr;
		if (!instance) throw std::invalid_argument("Unknown instance");
		if (method=="stop") return stop(entry);
		if (method=="keyboard") return pluginServices::keyboard(*instance,args);
		if (method=="display") return pluginServices::display(*instance,args,io);
		if (method=="snapshot" && io) return pluginServices::snapshot(*instance,args,*io);
		if (method!="debug") throw std::invalid_argument("Unknown operation");
		auto cmd=args.at("command");
		if (!cmd.is_array() || cmd.empty() ||
			!(wire::isDebugRequest(cmd) || (cmd[0]==wire::pause && cmd.size()==2 && cmd[1].is_boolean()) ||
			(cmd[0]==wire::reset && cmd.size()==1))) throw std::invalid_argument("Invalid command");
		auto response=instance->transact(cmd);
		if (response.at(2)!="") throw std::runtime_error(response.at(2).get<std::string>());
		if (response.size()==7) return response.at(6);
		return {{"paused",response.at(3)},{"architecture",response.at(4)},{"registers",response.at(5)}};
	}

	bool stop(const std::shared_ptr<Entry>& entry) {
		if (auto instance = entry->get()) {
			instance->stop();
			std::unique_lock lock(instance->mutex);
			if (!instance->changed.wait_for(lock, 3s, [&] { return instance->exited; })) {
				// A local worker may still be finishing its normal save. Report
				// the wait accurately but never force it to exit.
				if (entry->folder.empty() && instance->cancelProcess) instance->cancelProcess();
				return false;
			}
		}
		return true;
	}
};
}
