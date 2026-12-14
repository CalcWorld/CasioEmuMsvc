#pragma once
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Peripheral/ScreenGate.hpp"
#include "Peripheral/OrdinaryLcdHistory.hpp"
#include "Snapshot.h"
#include "../../../McpPlugin/json.hpp"
#include <sstream>
#include <map>

extern float screen_flashing_brightness_coeff;
extern int screen_buffer_select;

namespace casioemu {
// All mutations are serialized with CPU execution by the native worker.
class DeviceTools {
	using J=nlohmann::json;
	Emulator& emu;
	SnapshotManager snapshots;
	bool loaded=false;
	struct Transfer { std::string bytes; bool uploading; };
	std::map<uint64_t,Transfer> transfers;
	static constexpr size_t chunk=256*1024, limit=128*1024*1024;
	static void check(bool ok) { if(!ok) throw std::invalid_argument("invalid device request"); }
	void open() {
		if(loaded) return;
		snapshots=SnapshotManager{};
		snapshots.SetAutoSavePath(emu.GetModelFilePath("snapshots.snapshot"));
		snapshots.LoadAutoSaveFile();
		loaded=true;
	}
public:
	explicit DeviceTools(Emulator& owner):emu(owner){}
	bool nx() const { return !emu.chipset.epscpu && !emu.chipset.t4x; }
	void detach(uint64_t channel) { transfers.erase(channel); }
	J hardware() const {
		J d={{"cps",emu.cycles.cycles_per_second},{"reference",!!emu.chipset.t4x}};
		if(nx()){
			d["threshold"]=screen_gate::Get().flashing_threshold;
			d["brightness"]=screen_flashing_brightness_coeff;
			d["buffer"]=screen_buffer_select;
			d["pd"]=emu.ModelDefinition.pd_value & 255;
		}
		return d;
	}
	void configure(const std::string& name,uint32_t value) {
		if(name=="cps"){
			check(value>=1 && value<=28);
			emu.cycles.Setup(Uint64(1)<<value,emu.cycles.timer_interval);
			return;
		}
		check(nx());
		if(name=="threshold" && value<=63) screen_gate::SetFlashingThreshold(value);
		else if(name=="brightness" && value>=100 && value<=800){
			ordinary_lcd_history::UntrackedChange change;
			screen_flashing_brightness_coeff=value/100.f;
		}
		else if(name=="buffer" && value<=2){
			ordinary_lcd_history::UntrackedChange change;
			screen_buffer_select=int(value);
		}
		else if(name=="pd" && value<=255) emu.ModelDefinition.pd_value=value;
		else if(name=="irq" && value>=5 && value<64) emu.chipset.RaiseMaskable(value);
		else check(false);
	}
	void reload() {
		const bool paused=emu.GetPaused();
		emu.SetPaused(true);
		std::string error;
		try { check(emu.chipset.ReloadRom(error)); }
		catch(...) { emu.SetPaused(paused); throw; }
		emu.SetPaused(paused);
	}
	J qr() {
		check(nx());
		emu.qr_code.Poll(emu);
		const auto s=emu.qr_code.GetState();
		J history=J::array();
		auto bin=[](const std::string& text){return J::binary(std::vector<uint8_t>(text.begin(),text.end()));};
		for(const auto& h:s.History) history.push_back({h.Id,h.Version,bin(h.Data)});
		return {{"active",s.Active},{"complete",s.Complete},{"version",s.Version},{"data",bin(s.Data)},
			{"current",s.RealCurrentPage},{"pages",s.RealTotalPages},{"partial",bin(s.RealCurrentPageData)},
			{"lengths",s.RealPageLengths},{"history",std::move(history)}};
	}
	J tree(){
		open();
		J rows=J::array();
		for(const auto& n:snapshots.Nodes)
			rows.push_back({n.Id,n.ParentId,n.Label,n.Timestamp,n.UncompressedStateSize,n.CompressedState.size(),n.PreviewPng.size()});
		return rows;
	}
	J snapshot(const J& q,std::vector<uint8_t> preview={}) {
		open();
		const auto channel=q.back().get<uint64_t>();
		const auto op=q.at(3).get<std::string>();
		auto number=[&](size_t i){
			check(i+1<q.size() && q.at(i).is_number_unsigned() && q[i]<=UINT32_MAX);
			return q[i].get<uint32_t>();
		};
		if(op=="snapshotChunk"){
			auto offset=number(4);
			check(q.size()==7 && q[5].is_binary());
			auto& block=q[5].get_binary();
			check(!block.empty() && block.size()<=chunk && offset+block.size()<=limit);
			if(!offset) transfers[channel]={{},true};
			auto& t=transfers.at(channel);
			check(t.uploading && offset==t.bytes.size());
			t.bytes.append(reinterpret_cast<const char*>(block.data()),block.size());
			return t.bytes.size();
		}
		if(op=="snapshotRead"){
			auto offset=number(4);
			auto& t=transfers.at(channel);
			check(!t.uploading && offset<t.bytes.size());
			const auto end=std::min(t.bytes.size(),offset+chunk);
			auto block=J::binary(std::vector<uint8_t>(t.bytes.begin()+offset,t.bytes.begin()+end));
			if(end==t.bytes.size()) transfers.erase(channel);
			return block;
		}
		if(op=="snapshotImport"){
			auto size=number(4);
			auto& t=transfers.at(channel);
			check(t.uploading && size==t.bytes.size());
			std::istringstream in(std::move(t.bytes),std::ios::binary);
			transfers.erase(channel);
			loaded=false;
			snapshots.Import(in);
			loaded=true;
			return true;
		}
		const auto id=number(4);
		const auto& nodes=snapshots.Nodes;
		auto it=std::find_if(nodes.begin(),nodes.end(),[id](auto& n){return n.Id==id;});
		check((!id && (op=="snapshotSave" || op=="snapshotExport")) || it!=nodes.end());
		if(op=="snapshotPreview") return J::binary(it->PreviewPng);
		if(op=="snapshotExport"){
			check(q.size()==7);
			std::ostringstream out(std::ios::binary);
			snapshots.Export(out,id,q[5].get<bool>());
			auto bytes=std::move(out).str();
			check(bytes.size()<=limit);
			transfers[channel]={std::move(bytes),false};
			return transfers[channel].bytes.size();
		}
		if(op=="snapshotLoad"){
			snapshots.LoadSnapshot(emu,id);
			emu.qr_code.Reset(false);
			return true;
		}
		if(op=="snapshotDelete"){
			loaded=false;
			snapshots.DeleteNode(id);
			loaded=true;
			return true;
		}
		check(op=="snapshotSave" && q.size()==7 && q[5].is_string() && nodes.size()<100000);
		const bool wasPaused=emu.GetPaused();
		loaded=false;
		try {
			auto saved=snapshots.SaveSnapshot(emu,id,q[5].get<std::string>(),false,std::move(preview));
			loaded=true;
			return saved;
		} catch(...) { emu.SetPaused(wasPaused); throw; }
	}
};
}
