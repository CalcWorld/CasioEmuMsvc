#pragma once
#include "ModelCatalog.hpp"

namespace casioemu::server {
class LocalModels {
	Catalog& catalog;
	fs::path models;
	// Only topology changes serialize across model directories.
	std::mutex importMutex;
	// Retain the canonical parent even if an external removal also deletes a
	// configured symlink. A refresh can then retire stale idle entries safely.
	fs::path resolvedModels;

	std::shared_ptr<Entry> local(const std::string& id) const {
		auto entry=catalog.find(id);
		if (!entry || entry->folder.empty()) throw ServiceError(Failure::missing,"not-found");
		return entry;
	}

public:
	LocalModels(Catalog& catalog, fs::path root) : catalog(catalog), models(std::move(root)) {}

	void scan(bool initial=false) {
		std::lock_guard lock(importMutex);
		auto unavailable=[initial] {
			if (initial) logger::Warn("Catalog","Configured model directory is unavailable");
			else throw ServiceError(Failure::unavailable,"model-storage-unavailable");
		};
		if (models.empty()) return unavailable();
		std::error_code error;
		if (initial) {
			fs::create_directories(models,error);
			if (error) {
				logger::Warn("Catalog","Cannot prepare configured model directory: %s",error.message().c_str());
				return;
			}
		}
		const auto status=fs::status(models,error);
		if (status.type()==fs::file_type::not_found &&
			(!error || error==std::errc::no_such_file_or_directory)) {
			// A missing directory is an empty library, not an instruction
			// to create one. Never discard entries on an inaccessible root.
			if (!initial) {
				if (!resolvedModels.empty()) catalog.removeMissing(resolvedModels,{});
				else {
					auto root=fs::weakly_canonical(models,error);
					if (error) return unavailable();
					catalog.removeMissing(root,{});
				}
			}
			return;
		}
		if (error || !fs::is_directory(status)) return unavailable();
		const auto root=fs::canonical(models,error);
		if (error) return unavailable();
		resolvedModels=root;
		std::set<std::string> seen;
		for (fs::directory_iterator it(root,error),end;!error && it!=end;it.increment(error)) {
			const auto& file=*it;
			try {
				if (file.is_symlink() || !file.is_directory() || file.path().filename().string().starts_with(".")) continue;
				auto id=catalog.add(file.path(),false,initial,!initial);
				if (!id.empty()) seen.insert(std::move(id));
			} catch (const std::exception& e) { logger::Warn("Catalog","Skipping model %s: %s",file.path().filename().string().c_str(),ModelErrorForLog(e).c_str()); }
		}
		if (error) return unavailable();
		if (!initial) catalog.removeMissing(root,seen);
	}

	void importModel(const std::string& bytes, const std::string& name, const std::string& password) {
		std::lock_guard lock(importMutex);
		library::importPackage(models,bytes,name,password,[this](const fs::path& dest) {
			if (catalog.add(dest,false).empty()) throw ServiceError(Failure::invalid,"invalid-model");
			resolvedModels=dest.parent_path();
		});
	}

	void importFiles(const std::string& bytes) {
		std::lock_guard lock(importMutex);
		library::importFiles(models,bytes,[this](const fs::path& dest) {
			if (catalog.add(dest,false).empty()) throw ServiceError(Failure::invalid,"invalid-model");
			resolvedModels=dest.parent_path();
		});
	}

	Json cloneModel(const std::string& id,const Json& options) {
		std::lock_guard topology(importMutex);
		auto entry=local(id);
		std::lock_guard operation(entry->operationMutex);
		if (entry->retired || entry->folder.parent_path()!=fs::canonical(models) || fs::canonical(entry->folder)!=entry->folder)
			throw ServiceError(Failure::missing,"not-found");
		std::string copy;
		library::cloneModel(entry->folder,options,[&](const fs::path& dest) {
			copy=catalog.add(dest,false);
			if (copy.empty()) throw ServiceError(Failure::invalid,"invalid-model");
		});
		return {{"id",copy}};
	}

	void deleteModel(const std::string& id) {
		std::lock_guard topology(importMutex);
		auto entry=local(id);
		std::lock_guard operation(entry->operationMutex);
		const auto& folder=entry->folder;
		if (entry->retired || folder.parent_path()!=fs::canonical(models) ||
			fs::is_symlink(folder) || !fs::is_directory(folder) || fs::canonical(folder)!=folder)
			throw ServiceError(Failure::missing,"not-found");
		if (Catalog::active(entry).first) throw ServiceError(Failure::conflict,"running");
		fs::remove_all(folder);
		std::lock_guard lock(catalog.mutex);
		std::lock_guard state(entry->mutex);
		entry->retired=true;
		catalog.entries.erase(id);
		if(catalog.selected==id) catalog.selected.clear();
	}

	std::string exportModel(const std::string& id,const std::string& password) {
		auto entry=local(id);
		std::lock_guard operation(entry->operationMutex);
		if (entry->retired || entry->folder.parent_path()!=fs::canonical(models) || fs::canonical(entry->folder)!=entry->folder)
			throw ServiceError(Failure::missing,"not-found");
		return library::exportPackage(entry->folder,password);
	}

	fs::path panel(const std::string& id,const std::string& version) {
		auto entry=local(id);
		if (!version.empty()) {
			auto [active,_]=Catalog::active(entry);
			if (active && active->presentation.at("panelRevision")==version) return active->panel;
		}
		std::lock_guard lock(entry->mutex);
		return entry->image;
	}

	Json editor(const std::string& id) {
		auto entry=local(id);
		std::lock_guard operation(entry->operationMutex);
		if (entry->retired) throw ServiceError(Failure::missing,"not-found");
		auto result=library::readEditor(entry->folder);
		result["panelRevision"]=panelRevision(entry->folder/result.at("general").at("interfacePath").get<std::string>());
		return result;
	}


	Json save(const std::string& id,const Json& change) {
		auto entry=local(id);
		std::lock_guard operation(entry->operationMutex);
		if (entry->retired) throw ServiceError(Failure::missing,"not-found");
		if (const auto instance=entry->get()) {
			std::lock_guard lock(instance->mutex);
			if (!instance->exited && !instance->latest) throw ServiceError(Failure::conflict,"starting");
		}
		auto update=library::saveEditor(entry->folder,change);
		auto info=library::inspectFirmware(entry->folder,update);
		auto image=entry->folder/update.interface_path;
		info.update(Json{{"name",update.model_name},{"hardware",update.hardware_id},{"real",update.real_hardware}});
		info.update(panelMetadata(update,panelRevision(image)));
		std::set<int> keys;
		for (const auto& button:update.buttons) keys.insert(button.kiko);
		{
			// Keep saved metadata and path/key snapshot in sync. Retirement
			// takes the same operation lock and cannot replace this entry.
			std::lock_guard catalogLock(catalog.mutex);
			std::lock_guard stateLock(entry->mutex);
			entry->info.update(info);
			entry->image=std::move(image);
			entry->keys=std::move(keys);
			++entry->editorRevision;
		}
		auto result=library::editorSnapshot(entry->folder,update);
		result["panelRevision"]=info.at("panelRevision");
		return result;
	}
};
}
