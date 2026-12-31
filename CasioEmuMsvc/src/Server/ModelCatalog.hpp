#pragma once
#include "Instance.hpp"
#include "ResourceCache.hpp"
#include "CoreProcess.hpp"
#include "Models/ModelLibrary.hpp"
#include <random>
#include <fstream>
#include "Peripheral/LcdPlatform.hpp"
#include <thread>
#ifdef CASIOEMU_SERVER_ONLINE
#include "Online/OnlineModelPackage.h"
#include "Online/OnlineModelClient.h"
#endif

namespace casioemu::server {
using library::ServiceError;
using library::Failure;

inline Json panelMetadata(const ModelInfo& model, const std::string& revision) {
	const auto& face=model.sprites.at("rsd_interface");
	return {{"width",face.dest.w},{"height",face.dest.h},{"source",wire::rect(face.src)},
		{"face",wire::rect(face.dest)},{"board",!model.board_path.empty()},
		{"panelSvg",IsSvgInterface(model.interface_path)},{"panelRevision",revision}};
}

inline bool validLcdSettings(const Json& value) {
	if (!value.is_object() || value.size()!=2 || !value.contains("ghosting") ||
		!value.at("ghosting").is_boolean() || !value.contains("fps") || !value.at("fps").is_number_integer()) return false;
	const auto& fps=value.at("fps");
	return fps==15 || fps==30 || fps==60 || fps==90 || fps==120 || fps==144;
}

inline Json readLcdSettings() {
	std::ifstream file("config/lcd.json");
	if (file) {
		auto value=Json::parse(file,nullptr,false);
		if (validLcdSettings(value)) return value;
	}
	return {{"ghosting",lcd_platform::kDefaultGhosting},{"fps",60}};
}

// Tracks live workers, including those removed from the catalog during logout.
// Reuse is decided under the entry lock before reserving a new slot.
struct InstanceSlots {
	unsigned limit;
	std::mutex mutex;
	std::vector<std::weak_ptr<Instance>> workers;

    Json lcd=readLcdSettings();
#ifdef __ANDROID__
    bool foreground=true;
    void setForeground(bool value) {
        std::lock_guard lock(mutex);
        if (foreground==value) return;
        foreground=value;
        for (auto& ref:workers) if (auto worker=ref.lock()) {
            std::lock_guard state(worker->mutex);
            worker->foreground=value;
            if (!value) {
                // The worker releases its entire matrix on this private command.
                // Reset host ownership atomically as well, including stale
                // generation ledgers after a reset or debugger restore.
                ++worker->generation;
                worker->owners.clear();worker->pluginKeys.clear();
                for (auto& [_,channel]:worker->channels) {
                    channel.held.clear();channel.seen=worker->generation;
                }
            }
            worker->forward({wire::mobileForeground,value});
        }
    }
#endif

	// Only visit live slots. The first frame publishes the immutable
	// presentation; a reserved slot may still be under construction.
	Json activity() {
		std::lock_guard lock(mutex);
		Json items=Json::array();
		for (auto& ref:workers) if (auto worker=ref.lock()) {
			std::lock_guard state(worker->mutex);
			if (worker->latest && !worker->closing && !worker->exited)
				items.push_back({{"name",worker->presentation.at("name")},{"startedAt",worker->startedAt}});
		}
		return items;
	}

	Json displaySettings() {
		std::lock_guard lock(mutex);
		return lcd;
	}

	void saveDisplaySettings(const Json& value) {
		std::lock_guard lock(mutex);
		fs::create_directories("config");
		std::ofstream file("config/lcd.json.tmp");
		file.exceptions(std::ios::failbit|std::ios::badbit);
		file << value.dump();
		file.close();
		fs::rename("config/lcd.json.tmp","config/lcd.json");
		lcd=value;
		for (auto& ref:workers) if (auto worker=ref.lock()) {
			std::lock_guard state(worker->mutex);
			worker->forward({wire::lcdSettings,lcd});
		}
	}

	void check(const std::shared_ptr<Instance>& reserve={}) {
		std::lock_guard lock(mutex);
		std::erase_if(workers,[](const auto& ref) {
			auto worker=ref.lock();
			if (!worker) return true;
			std::lock_guard state(worker->mutex);
			return worker->exited;
		});
		if (limit && workers.size()>=limit) throw ServiceError(Failure::conflict,"instance-limit");
		if (reserve) {
			// Queue the initial settings before publishing the worker. Later edits
			// follow on the same FIFO, even during model loading.
			reserve->forward({wire::lcdSettings,lcd});
#ifdef __ANDROID__
            if (!foreground) {reserve->foreground=false;reserve->forward({wire::mobileForeground,false});}
#endif
			workers.push_back(reserve);
		}
	}
};

struct Entry {
	std::string id; // Catalog instance ID, never a model path or online provider ID.
	fs::path folder, image;
#ifdef CASIOEMU_SERVER_ONLINE
	std::string onlinePayload, renderedPanel, panelMime;
#endif
	Json info;
	std::set<int> keys;
	bool tiKeyboard=false;
	unsigned editorRevision=0;
	// Disk and launch operations serialize only within this model. Never wait
	// for this mutex while holding Catalog::mutex or the short state mutex.
	std::mutex operationMutex;
	std::mutex mutex;
	std::shared_ptr<Instance> current;
	bool retired=false;

	std::shared_ptr<Instance> get() {
		std::lock_guard lock(mutex);
		return current;
	}

	std::shared_ptr<Instance> start(const char* executable, InstanceSlots& slots, bool* created=nullptr,
			const std::shared_ptr<Instance>& restart={}) {
		std::lock_guard operation(operationMutex);
		std::unique_lock lock(mutex);
		// Keep the old ID visible to reconnecting clients and the online catalog
		// until the replacement is published. Never wait with the entry locked.
		struct RestartGuard {
			std::shared_ptr<Instance> worker;
			~RestartGuard() {
				if (!worker) return;
				std::lock_guard state(worker->mutex);
				worker->restarting=false;
			}
		} guard;
		if (restart) {
			if (retired || restart!=current) return {};
			lock.unlock();
			{
				std::unique_lock state(restart->mutex);
				if (restart->closing || restart->exited) return {};
				guard.worker=restart;
				restart->restarting=true;
				restart->stopLocked();
				if (!restart->changed.wait_for(state,10s,[&]{return restart->exited;}))
					throw ServiceError(Failure::unavailable,"stop-timeout");
			}
			lock.lock();
		} else if (current) {
			std::lock_guard stateLock(current->mutex);
			if (!current->exited) return current;
			if (folder.empty()) return {};
		}
		if (retired) return {};
		auto instance = std::make_shared<Instance>();
		slots.check(instance);
		instance->validKeys = keys;
		instance->tiKeyboard = tiKeyboard;
		instance->panel=image;
		instance->presentation={{"name",info.at("name")},{"width",info.at("width")},{"height",info.at("height")}};
		for (auto field:{"source","face","board","panelSvg","panelRevision"}) instance->presentation[field]=info.at(field);
		auto initial=folder.string();
#ifdef CASIOEMU_SERVER_ONLINE
		if(folder.empty()) initial=onlinePayload;
#endif
		logger::Info("Worker","Starting instance %s",id.c_str());
		if (!LaunchCore(executable,id,instance->pipe,[instance,id=id] {
			logger::Info("Worker","Instance %s exited",id.c_str());
			std::lock_guard lock(instance->mutex);
			instance->closing = instance->exited = true;
			instance->changed.notify_all();
        }, folder.empty()? &instance->cancelProcess : nullptr)) {
			logger::Error("Worker","Cannot start instance %s",id.c_str());
			return {};
		}
		std::thread([instance,initial=std::move(initial)]() mutable {
			instance->writeCommands(std::move(initial));
		}).detach();
		std::thread([instance]{instance->receive();}).detach();
		if (created) *created=true;
		return current = instance;
	}
};

struct Catalog {
	mutable std::mutex mutex;
	std::map<std::string, std::shared_ptr<Entry>> entries;
	std::string selected;
	std::vector<std::pair<std::shared_ptr<Entry>,ModelInfo>> waitingForFirmware;
	// Import and directory rescan serialize at the caller; rescanning a known
	// directory also serializes with that model's editor, export and startup.
	std::string add(const fs::path& folder, bool initial, bool deferFirmware=false, bool rescan=false) {
		const auto canonical = fs::canonical(folder);
		uint64_t hash = 14695981039346656037ull;
		for (unsigned char c : canonical.string()) hash = (hash ^ c) * 1099511628211ull;
		const auto id = std::to_string(hash);
		auto previous=find(id);
		std::unique_lock<std::mutex> operation;
		if (previous) {
			if (previous->folder!=canonical) throw std::runtime_error("Model ID collision");
			if (!rescan) {
				if (initial) { std::lock_guard lock(mutex); selected=id; }
				return id;
			}
			operation=std::unique_lock(previous->operationMutex);
		}
		ModelInfo m{};
		std::string error, diagnostic;
		// Do not rewrite the cache while an existing worker may be starting.
		if (!LoadModelInfoFromFolder(folder,m,nullptr,&error,!rescan,&diagnostic) ||
			!m.sprites.count("rsd_interface") || (!m.sprites.count("rsd_pixel") && m.hardware_id != HW_SOLARII) ||
			!fs::is_regular_file(folder/m.rom_path) || !fs::is_regular_file(folder/m.interface_path) ||
			(!m.flash_path.empty() && !fs::is_regular_file(folder/m.flash_path))) {
			if (initial) throw ModelDiagnosticError("Cannot load model: "+error,"Cannot load model: "+(diagnostic.empty()?"missing required asset or sprite":diagnostic));
			return {};
		}
		auto entry = std::make_shared<Entry>();
		entry->id=id;
		entry->folder = canonical;
		entry->image = entry->folder/m.interface_path;
		auto filename = folder.filename().u8string();
		entry->info = {{"id",id},{"name",m.model_name},{"folder",std::string(filename.begin(),filename.end())},
			{"hardware",m.hardware_id},{"real",m.real_hardware}};
		entry->tiKeyboard=m.hardware_id==HW_TI_MATH_PRINT;
		entry->info.update(panelMetadata(m,panelRevision(entry->image)));
		if (deferFirmware)
			entry->info.update(Json{{"version",nullptr},{"romNames",Json::array()},{"checksum",{{"status","unchecked"},{"actual",nullptr},{"expected",nullptr}}}});
		else entry->info.update(library::inspectFirmware(folder,m));
		for (const auto& button : m.buttons) entry->keys.insert(button.kiko);
		std::lock_guard lock(mutex);
		if (previous) {
			// Keep identity/current worker; only the next-launch configuration
			// changes. operationMutex excludes retirement during preparation.
			std::lock_guard stateLock(previous->mutex);
			previous->info=std::move(entry->info);
			previous->image=std::move(entry->image);
			previous->keys=std::move(entry->keys);
			previous->tiKeyboard=entry->tiKeyboard;
			++previous->editorRevision;
		} else {
			if (deferFirmware) waitingForFirmware.emplace_back(entry,std::move(m));
			entries.try_emplace(id,std::move(entry));
		}
		if (initial) selected = id;
		return id;
	}

	void inspectWaiting(const std::atomic<bool>& stop) {
		for (const auto& [entry, model]:waitingForFirmware) {
			if (stop.load()) break;
			try {
				auto info=library::inspectFirmware(entry->folder,model);
				std::lock_guard lock(mutex);
				std::lock_guard stateLock(entry->mutex);
				if (!entry->retired && !entry->editorRevision) entry->info.update(info);
			} catch(const std::exception&) {
				std::lock_guard lock(mutex);
				std::lock_guard stateLock(entry->mutex);
				if (!entry->retired && !entry->editorRevision) entry->info["checksum"]["status"]="unavailable";
			}
		}
		waitingForFirmware.clear();
	}

	std::shared_ptr<Entry> find(const std::string& id) const {
		std::lock_guard lock(mutex);
		auto it = entries.find(id.empty() ? selected : id);
		return it == entries.end() ? nullptr : it->second;
	}

	static std::pair<std::shared_ptr<Instance>,const char*> active(const std::shared_ptr<Entry>& entry) {
		if (auto instance=entry->get()) {
			std::lock_guard lock(instance->mutex);
			if (instance->restarting) return {instance,"starting"};
			if (!instance->exited) {
				auto state=instance->closing?"closing":instance->latest?"running":"starting";
				return {std::move(instance),state};
			}
		}
		return {nullptr,"off"};
	}

	static std::string state(const std::shared_ptr<Entry>& entry) { return active(entry).second; }

	void pluginFailures(Json& plugins,bool includeOnline) {
		std::lock_guard guard(mutex);
		for (const auto& [id,entry]:entries) {
			if (!includeOnline && entry->folder.empty()) continue;
			auto instance=entry->get();
			if (!instance) continue;
			std::lock_guard lock(instance->mutex);
			if (instance->exited || instance->pluginFailures.empty()) continue;
			for (auto& item:plugins) {
				const auto key=item.at("id").get<std::string>();
				if (!instance->pluginFailures.contains(key)) continue;
				auto message=instance->presentation.at("name").get<std::string>()+": "+
					instance->pluginFailures.at(key).get<std::string>();
				if (item.contains("failure")) message=item["failure"].get<std::string>()+"\n"+message;
				item["failure"]=message;
			}
		}
	}

	Json instances(bool includeOnline) {
		std::lock_guard lock(mutex);
		Json items=Json::array();
		for (const auto& [id,entry]:entries) {
			const bool online=entry->folder.empty();
			if (online && !includeOnline) continue;
			const auto [instance,status]=active(entry);
			if (instance) {
				auto info=instance->presentation;
				info.update(Json{{"id",id},{"modelId",online?entry->info.at("modelId"):Json(id)},{"online",online},{"state",status}});
				items.push_back(std::move(info));
			}
		}
		return {{"instances",std::move(items)}};
	}

#ifdef CASIOEMU_SERVER_ONLINE
	// Keep polling independent of provider I/O. Only the serialized online
	// command handler may download or publish a new model.
	std::vector<OnlineModelEntry> onlineModels;
	std::string downloading;
	Json onlineList() {
		std::lock_guard lock(mutex);
		std::map<std::string,Json> active;
		for (auto it=entries.begin();it!=entries.end();) {
			auto entry=it->second;
			if (!entry->folder.empty()) {++it;continue;}
			auto status=state(entry);
			if (status=="off") {
				if (!entry->get()) {++it;continue;}
				it=entries.erase(it);
				continue;
			}
			auto info=entry->info;
			const auto modelId=info.at("modelId").get<std::string>();
			info.erase("modelId");
			info["id"]=modelId;
			info["instanceId"]=it->first;
			info["state"]=status;
			active.emplace(modelId,std::move(info));
			++it;
		}
		Json items=Json::array();
		for (const auto& m:onlineModels) {
			if (auto it=active.find(m.id);it!=active.end()) {
				items.push_back(std::move(it->second));
				active.erase(it);
			} else items.push_back({{"id",m.id},{"name",m.name},{"family",m.model_type},{"real",m.real_hardware},
				{"instanceId",nullptr},{"state",downloading==m.id?"starting":"off"}});
		}
		// A provider may delist a model while its instance is still running.
		for (auto& [id,info]:active) items.push_back(std::move(info));
		return items;
	}

	void clearOnline() {
		std::vector<std::shared_ptr<Instance>> stopping;
		{
			std::lock_guard lock(mutex);
			onlineModels.clear();
			downloading.clear();
			for (auto it=entries.begin();it!=entries.end();) {
				if (!it->second->folder.empty()) {++it;continue;}
				auto entry=it->second;
				std::lock_guard entryLock(entry->mutex);
				it->second->retired=true;
				if (auto instance=it->second->current) stopping.push_back(instance);
				it=entries.erase(it);
			}
		}
		for (auto& instance:stopping) instance->stop();
		const auto deadline=std::chrono::steady_clock::now()+3s;
		for (auto& instance:stopping) {
			std::unique_lock lock(instance->mutex);
			if (!instance->changed.wait_until(lock,deadline,[&]{return instance->exited;}) && instance->cancelProcess)
				instance->cancelProcess();
		}
	}
	void discardUnstarted(const std::string& id) {
		std::lock_guard lock(mutex);
		auto i=entries.find(id);
		if(i!=entries.end() && i->second->folder.empty() && !i->second->get()) entries.erase(i);
	}
	std::string addOnline(const OnlineModelEntry& model, const Bytes& archive) {
		const auto& modelId=model.id;
		auto resources=LoadOnlineModelPackage(archive,modelId);
		ModelInfo m;
		if (!LoadModelInfoFromResourceStore(*resources,m)) throw std::runtime_error("Invalid online model");
		auto entry=std::make_shared<Entry>();
		const auto& face=m.sprites.at("rsd_interface").dest;
		if (face.w<=0 || face.h<=0) throw std::runtime_error("Invalid online panel size");
		entry->info={{"modelId",modelId},{"name",model.name},
			{"family",model.model_type},{"real",model.real_hardware}};
		entry->onlinePayload=std::string(1,'\0')+modelId+std::string(1,'\0');
		entry->onlinePayload.append(reinterpret_cast<const char*>(archive.data()),archive.size());
		auto panel=resources->Read(m.interface_path);
		entry->renderedPanel.assign(panel.begin(),panel.end());
		entry->tiKeyboard=m.hardware_id==HW_TI_MATH_PRINT;
		entry->info.update(panelMetadata(m,contentHash(entry->renderedPanel)));
		entry->panelMime=IsSvgInterface(m.interface_path)?"image/svg+xml":"image/png";
		for (const auto& btn:m.buttons) entry->keys.insert(btn.kiko);
		std::lock_guard lock(mutex);
		std::random_device r;
		std::string id;
		do { id=std::to_string((uint64_t(r())<<32)|r()); } while (entries.contains(id));
		entry->id=id;
		entries.emplace(id,std::move(entry));
		return id;
	}
#endif
	void removeMissing(const fs::path& root, const std::set<std::string>& seen) {
		std::vector<std::pair<std::string,std::shared_ptr<Entry>>> missing;
		{
			std::lock_guard lock(mutex);
			for (const auto& [id,entry]:entries)
				if (entry->folder.parent_path()==root && !seen.contains(id)) missing.emplace_back(id,entry);
		}
		for (const auto& [id,entry]:missing) {
			std::lock_guard operation(entry->operationMutex);
			std::lock_guard lock(mutex);
			const auto it=entries.find(id);
			if (it==entries.end() || it->second!=entry) continue;
			std::lock_guard stateLock(entry->mutex);
			if (entry->current) {
				std::lock_guard instanceLock(entry->current->mutex);
				if (!entry->current->exited) continue;
			}
			entry->retired=true;
			entries.erase(it);
		}
	}
	void stopAll() {
		std::vector<std::shared_ptr<Instance>> workers;
		{
			std::lock_guard lock(mutex);
			for (auto& [id,entry]:entries) if (auto i=entry->get()) workers.push_back(i);
		}
		for (auto& worker:workers) worker->stop();
		const auto deadline=std::chrono::steady_clock::now()+10s;
		for (auto& worker:workers) {
			std::unique_lock state(worker->mutex);
			if (!worker->changed.wait_until(state,deadline,[&]{return worker->exited;}) && worker->cancelProcess)
				worker->cancelProcess();
		}
	}

	Json list() {
		std::lock_guard lock(mutex);
		Json items = Json::array();
		for (auto& [id, entry] : entries) {
			if (entry->folder.empty()) continue; // Online launches never enter the local library.
			auto info = entry->info;
			const auto [instance,status]=active(entry);
			info["state"]=status;
			info["instanceId"]=instance?Json(id):Json(nullptr);
			info["activePresentation"]=instance?instance->presentation:Json(nullptr);
			items.push_back(std::move(info));
		}
		return {{"models",items},{"selected",selected}};
	}
};
}
