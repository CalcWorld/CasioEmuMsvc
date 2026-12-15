#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/CPU.hpp"
#include "Peripheral/Keyboard.hpp"
#include "Snapshot.h"
#include <algorithm>
#include <mutex>

namespace casioemu {

// Snapshot file format, integrity checks and hardware serialization stay in
// SnapshotManager. Adapters share one persistent tree per emulator.
struct DebugSnapshotMetadata {
	uint32_t Id, ParentId;
	std::string Label;
	int64_t Timestamp;
	uint64_t UncompressedStateSize;
	size_t CompressedSize, PreviewSize;
};

template<class F> decltype(auto) WithSnapshotTree(Emulator& emu,F&& f) {
	const std::lock_guard lock(emu.access_mx);
	if (!emu.snapshotsLoaded) {
		SnapshotManager next;
		next.SetAutoSavePath(emu.GetModelFilePath("snapshots.snapshot"));
		next.LoadAutoSaveFile();
		emu.snapshots=std::move(next);
		emu.snapshotsLoaded=true;
	}
	// Callers must return copies, not handles into the mutable tree.
	return std::forward<F>(f)(emu.snapshots);
}

inline std::vector<DebugSnapshotMetadata> DebugSnapshotTree(Emulator& emu) {
	return WithSnapshotTree(emu,[](const SnapshotManager& tree){
		std::vector<DebugSnapshotMetadata> rows;
		rows.reserve(tree.Nodes.size());
		for (const auto& n:tree.Nodes)
			rows.push_back({n.Id,n.ParentId,n.Label,n.Timestamp,n.UncompressedStateSize,n.CompressedState.size(),n.PreviewPng.size()});
		return rows;
	});
}

inline std::vector<uint8_t> DebugSnapshotPreview(Emulator& emu,uint32_t id) {
	return WithSnapshotTree(emu,[&](const SnapshotManager& tree){
		for (const auto& n:tree.Nodes) if(n.Id==id) return n.PreviewPng;
		return std::vector<uint8_t>{};
	});
}

inline uint32_t SaveDebugSnapshot(Emulator& emu,SnapshotManager& tree,uint32_t parent,const std::string& label,
		bool preview,std::vector<uint8_t> supplied = {}) {
	const std::lock_guard lock(emu.access_mx);
	const bool paused=emu.GetPaused();
	if (tree.Nodes.size() >= 100000 || (parent &&
		std::none_of(tree.Nodes.begin(),tree.Nodes.end(),[&](const auto& n){ return n.Id==parent; })))
		throw std::invalid_argument("Invalid snapshot parent or limit");
	try {
		return tree.SaveSnapshot(emu,parent,label,preview,std::move(supplied));
	} catch (...) {
		emu.SetPaused(paused);
		throw;
	}
}
inline uint32_t SaveDebugSnapshot(Emulator& emu,uint32_t parent,const std::string& label,
		bool preview=true,std::vector<uint8_t> supplied={}) {
	return WithSnapshotTree(emu,[&](SnapshotManager& tree) {
		return SaveDebugSnapshot(emu,tree,parent,label,preview,std::move(supplied));
	});
}

inline void NotifyDebugStateRestored(Emulator& emu) {
	if (auto* keyboard=emu.chipset.QueryInterface<IKeyboardAutomation>()) keyboard->ReleaseAll();
	if (!emu.chipset.t4x && !emu.chipset.epscpu) emu.chipset.cpu.stack.get()->clear();
	emu.qr_code.Reset(false);
	emu.debugEvents.state_restored.Emit();
}

inline void RestoreDebugSnapshot(Emulator& emu,SnapshotManager& tree,uint32_t id) {
	const std::lock_guard lock(emu.access_mx);
	tree.LoadSnapshot(emu,id);
	NotifyDebugStateRestored(emu);
}
inline void RestoreDebugSnapshot(Emulator& emu,uint32_t id) {
	WithSnapshotTree(emu,[&](SnapshotManager& tree) { RestoreDebugSnapshot(emu,tree,id); });
}

inline bool DeleteDebugSnapshot(Emulator& emu,uint32_t id) {
	return WithSnapshotTree(emu,[&](SnapshotManager& tree) {
		const auto before=tree.Nodes.size();
		tree.DeleteNode(id);
		return before!=tree.Nodes.size();
	});
}

inline void ImportDebugSnapshots(Emulator& emu,const std::filesystem::path& path) {
	WithSnapshotTree(emu,[&](SnapshotManager& tree) { tree.ImportFromFile(path); });
}
inline void ExportDebugSnapshots(Emulator& emu,const std::filesystem::path& path,uint32_t id=0,bool subtree=false) {
	WithSnapshotTree(emu,[&](const SnapshotManager& tree) {
		if(!id) tree.ExportAll(path);
		else if(subtree) tree.ExportSubtree(path,id);
		else tree.ExportNode(path,id);
	});
}

} // namespace casioemu
