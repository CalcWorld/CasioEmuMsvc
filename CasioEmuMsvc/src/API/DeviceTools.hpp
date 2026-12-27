#pragma once
#include "Peripheral/Keyboard.hpp"
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Peripheral/ScreenGate.hpp"
#include "Peripheral/OrdinaryLcdHistory.hpp"
#include "DebugSnapshots.hpp"
#include "DebugHardware.hpp"
#include "../Rop/Compiler.h"
#include "../Rop/DatabaseParser.h"
#include "../../third_party/nlohmann/json.hpp"
#include <sstream>
#include <map>
#include <cctype>
#include <regex>
#include <vector>

#include "Core/RuntimeState.hpp"

namespace casioemu {
// All mutations are serialized with CPU execution by the native worker.
class DeviceTools {
	using J=nlohmann::json;
	Emulator& emu;
	struct Transfer { std::string bytes; bool uploading; };
	std::map<uint64_t,Transfer> transfers;
	struct RopCustom { std::string name; std::vector<std::pair<uint32_t,std::vector<uint8_t>>> pairs; };
	struct CompilerDiagnostic { std::string severity; int line=0; std::string message; };
	std::vector<RopCustom> ropCustom;
	lc::CommandDatabase compilerDb;
	bool compilerDbLoaded=false;
	std::string compilerSource="home:\n    hex 30 30 30 30\nmsg:\n    str \"HELLO\"\n    0x1234\n";
	std::vector<uint8_t> compilerOutput;
	uint32_t compilerBase=0x8154;
	uint32_t compilerRequestedBase=0x8154;
	std::vector<CompilerDiagnostic> compilerDiagnostics;
	bool compilerOk=false;
	bool compilerRan=false;
	int compilerDbCommands=0;
	int compilerDbLabels=0;
	std::string compilerDbName;
	static constexpr size_t chunk=256*1024, limit=128*1024*1024;
	static void check(bool ok) { if(!ok) throw std::invalid_argument("invalid device request"); }
	static std::vector<uint8_t> decodeHex(const std::string& text) {
		std::string clean;
		for (const auto c:text) if (!std::isspace(static_cast<unsigned char>(c))) clean+=c;
		check(clean.size()%2==0 && clean.size()<=131072);
		std::vector<uint8_t> out;
		for (size_t i=0;i<clean.size();i+=2) {
			check(std::isxdigit(static_cast<unsigned char>(clean[i])) && std::isxdigit(static_cast<unsigned char>(clean[i+1])));
			out.push_back(static_cast<uint8_t>(std::stoul(clean.substr(i,2),nullptr,16)));
		}
		return out;
	}
	void requireRop() const { check(nx() && HasInputArea(emu.hardware_id)); }
	uint32_t ropBase() const { return static_cast<uint32_t>(GetInputAreaOffset(emu.hardware_id)); }
	uint32_t ropLimit() const {
		return std::min<uint32_t>(0x100000,static_cast<uint32_t>(GetRamBaseAddr(emu.hardware_id)+GetRamEditorSize(emu.hardware_id)));
	}
	J ropState() {
		requireRop();
		const auto count=std::min<uint32_t>(1024,ropLimit()-ropBase());
		std::vector<uint8_t> input(count);
		for (uint32_t i=0;i<count;++i) input[i]=emu.chipset.mmu.ReadData(ropBase()+i,false);
		J custom=J::array();
		for (const auto& inj:ropCustom) {
			J pairs=J::array();
			for (const auto& [address,data]:inj.pairs) pairs.push_back({address,J::binary(data)});
			custom.push_back({inj.name,std::move(pairs)});
		}
		return {{"base",ropBase()},{"size",count},{"input",J::binary(std::move(input))},{"custom",std::move(custom)}};
	}
	void ropInject(uint32_t address,const std::vector<uint8_t>& bytes) {
		requireRop();
		check(!bytes.empty() && bytes.size()<=65536 && address<ropLimit() && bytes.size()<=ropLimit()-address);
		for (size_t i=0;i<bytes.size();++i) emu.chipset.mmu.WriteData(address+static_cast<uint32_t>(i),bytes[i]);
	}
	void parseRopCustom(const std::string& text) {
		check(text.size()<=256*1024);
		std::string source;
		bool comment=false;
		for(const char c:text) {
			if(c=='#') { comment=true; continue; }
			if(c=='\n') { comment=false; source+=' '; continue; }
			if(!comment) source+=c;
		}
		std::vector<RopCustom> parsed;
		const std::regex block(R"(([A-Za-z0-9_][A-Za-z0-9_]*)\s*=\s*\{([^}]*)\})");
		const std::regex pair("((0[xX])?[0-9A-Fa-f]+\\s*=\\s*\\\"([0-9A-Fa-f\\s]+)\\\")");
		for (std::sregex_iterator it(source.begin(),source.end(),block),end;it!=end;++it) {
			RopCustom item; item.name=(*it)[1].str();
			for (std::sregex_iterator p((*it)[2].first,(*it)[2].second,pair),e;p!=e;++p) {
				auto addr=(*p)[0].str(); const auto equal=addr.find('=');
				item.pairs.push_back({static_cast<uint32_t>(std::stoul(addr.substr(0,equal),nullptr,16)),decodeHex((*p)[3].str())});
			}
			if (!item.pairs.empty()) parsed.push_back(std::move(item));
		}
		ropCustom=std::move(parsed);
	}
	void loadCompilerDatabase(const std::string& text,const std::string& name={}) {
		std::istringstream input(text);
		auto parsed=lcdb::parse(input);
		compilerDb=std::move(parsed.database);
		compilerDbLoaded=true;
		compilerOutput.clear();
		compilerRan=false;
		compilerOk=false;
		compilerDbCommands=parsed.commands;
		compilerDbLabels=parsed.dataLabels;
		compilerDbName=name;
		compilerDiagnostics.clear();
		compilerDiagnostics.push_back({"info",0,"database loaded: "+std::to_string(parsed.commands)+" commands, "+std::to_string(parsed.dataLabels)+" data labels"});
		for(const auto& diagnostic:parsed.diagnostics)
			compilerDiagnostics.push_back({diagnostic.severity==lcdb::Diagnostic::Severity::error?"error":"warning",diagnostic.line,diagnostic.message});
	}
	J compilerState() const {
		J bytes=J::binary(compilerOutput);
		J diagnostics=J::array();
		for(const auto& diagnostic:compilerDiagnostics)
			diagnostics.push_back({{"severity",diagnostic.severity},{"line",diagnostic.line},{"message",diagnostic.message}});
		return {{"source",compilerSource},{"bytes",std::move(bytes)},{"base",compilerBase},{"requestedBase",compilerRequestedBase},
			{"ok",compilerOk},{"compiled",compilerRan},{"diagnostics",std::move(diagnostics)},
			{"database",compilerDbLoaded},{"databaseName",compilerDbName},
			{"databaseCommands",compilerDbCommands},{"databaseLabels",compilerDbLabels}};
	}
	void compileCompilerSource(const std::string& source,uint32_t requestedBase) {
		compilerSource=source;
		compilerOutput.clear();
		compilerRequestedBase=requestedBase;
		compilerBase=requestedBase;
		compilerDiagnostics.clear();
		compilerRan=true;
		compilerOk=false;
		try {
			std::vector<std::string> lines;
			std::istringstream input(source);
			std::string line;
			while(std::getline(input,line)) lines.push_back(line);
			lc::Compiler compiler(compilerDb);
			compiler.compileLines(lines);
			compiler.finish();
			auto& state=compiler.state();
			if(state.home.has_value()) compilerBase=static_cast<uint32_t>(*state.home);
			compiler.resolveAdrOf(static_cast<int>(compilerBase));
			compilerOutput.reserve(state.result.size());
			for(const auto value:state.result) compilerOutput.push_back(static_cast<uint8_t>(value&0xff));
			check(compilerOutput.size()<=65536 && compilerBase<ropLimit() && compilerOutput.size()<=ropLimit()-compilerBase);
			compilerOk=true;
			compilerDiagnostics.push_back({"info",0,"compile success: "+std::to_string(compilerOutput.size())+" bytes"});
		} catch(const std::exception& error) {
			compilerDiagnostics.push_back({"error",0,error.what()});
		}
	}
	public:
	J rop(const J& q) {
		requireRop();
		const auto op=q.at(3).get<std::string>();
		if (op=="rop") return ropState();
		if (op=="ropInputAn") {
			check(q.size()==6 && q[4].is_number_unsigned());
			const auto size=q[4].get<uint32_t>();
			check(size<=ropLimit()-ropBase()-2);
			for (uint32_t i=0;i<size;++i) emu.chipset.mmu.WriteData(ropBase()+i,i>=100?0x31:0x31);
			if (size>100) emu.chipset.mmu.WriteData(ropBase()+100,0xa6);
			emu.chipset.mmu.WriteData(ropBase()+size,0xfd);
			emu.chipset.mmu.WriteData(ropBase()+size+1,0x20);
			return true;
		}
		if (op=="ropLoad") {
			check(q.size()==6 && q[4].is_binary());
			auto bytes=q[4].get_binary(); check(bytes.size()<=ropLimit()-ropBase());
			for (size_t i=0;i<bytes.size();++i) emu.chipset.mmu.WriteData(ropBase()+static_cast<uint32_t>(i),bytes[i]);
			return true;
		}
		if (op=="ropInject") {
			check(q.size()==7 && q[4].is_number_unsigned() && q[5].is_binary());
			ropInject(q[4].get<uint32_t>(),q[5].get_binary()); return true;
		}
		if (op=="ropCustomLoad") { check(q.size()==6 && q[4].is_string()); parseRopCustom(q[4].get<std::string>()); return true; }
		if (op=="ropCustomApply") {
			check(q.size()==6 && q[4].is_string());
			for (const auto& inj:ropCustom) if (inj.name==q[4].get<std::string>()) { for (const auto& [a,b]:inj.pairs) ropInject(a,b); return true; }
			throw std::invalid_argument("unknown injection");
		}
		if(op=="ropCompiler") return compilerState();
		if(op=="ropCompilerCompile") {
			check((q.size()==6 || q.size()==7) && q[4].is_string() &&
				(q.size()==6 || (q[5].is_number_unsigned() && q[5]<=0xffffff)));
			const auto requested=q.size()==7?q[5].get<uint32_t>():compilerRequestedBase;
			compileCompilerSource(q[4].get<std::string>(),requested);
			return compilerState();
		}
		if(op=="ropCompilerDatabaseLoad") { check(q.size()==6 && q[4].is_string()); loadCompilerDatabase(q[4].get<std::string>()); return compilerState(); }
		if(op=="ropCompilerDatabaseLoadNamed") {
			check(q.size()==7 && q[4].is_string() && q[5].is_string());
			loadCompilerDatabase(q[4].get<std::string>(),q[5].get<std::string>());
			return compilerState();
		}
		if(op=="ropCompilerDatabaseUnload") {
			check(q.size()==5);
			compilerDb=lc::CommandDatabase();
			compilerDbLoaded=false;
			compilerDbCommands=0;
			compilerDbLabels=0;
			compilerDbName.clear();
			compilerOutput.clear();
			compilerRan=false;
			compilerOk=false;
			compilerDiagnostics.clear();
			return compilerState();
		}
		if(op=="ropCompilerClearOutput") {
			check(q.size()==5);
			compilerOutput.clear();
			compilerRan=false;
			compilerOk=false;
			compilerDiagnostics.clear();
			return compilerState();
		}
		if(op=="ropCompilerInject") {
			check(q.size()==5 && compilerOk && !compilerOutput.empty());
			for(size_t i=0;i<compilerOutput.size();++i)
				emu.chipset.mmu.WriteData(compilerBase+static_cast<uint32_t>(i),compilerOutput[i],false);
			return true;
		}
		throw std::invalid_argument("invalid rop operation");
	}
public:
	explicit DeviceTools(Emulator& owner):emu(owner){}
	bool nx() const { return HasNxDeviceControls(emu); }
	void detach(uint64_t channel) { transfers.erase(channel); }
	J hardware() const {
		const auto state=ReadDebugHardware(emu);
		J d={{"cps",state.cycles_per_second},{"reference",state.reference_speed},
		     {"battery_voltage",emu.BatteryVoltage},{"solar_voltage",emu.SolarPanelVoltage}};
		if (auto* keyboard=emu.chipset.QueryInterface<IKeyboardAutomation>())
			if (auto mode=keyboard->Diagnostics()) d["factory_test"]=*mode;
		if(state.nx_controls){
			d["threshold"]=state.display.threshold;
			d["brightness"]=state.display.brightness;
			d["buffer"]=state.display.buffer;
			d["pd"]=state.pd;
		}
		return d;
	}
	J displaySettings(const J& fields) {
		auto state=ReadDebugHardware(emu);
		auto& d=state.display;
		if (!fields.empty()) {
			check(fields.is_object() && state.nx_controls);
			d.threshold=fields.value("flashing_threshold",d.threshold);
			d.brightness=fields.value("flashing_brightness",d.brightness);
			d.buffer=fields.value("buffer_select",d.buffer);
			d.fading=fields.value("fading_enabled",d.fading);
			d.blending=fields.value("fading_coefficient",d.blending);
			d.residual=fields.value("residual_enabled",d.residual);
			d.residual_alpha=fields.value("residual_alpha_scale",d.residual_alpha);
			d.audio=fields.value("audio_enabled",d.audio);
			check(std::isfinite(d.blending) && std::isfinite(d.residual_alpha));
			SetDebugDisplay(emu,d);
			state=ReadDebugHardware(emu);
		}
		return {{"flashing_threshold",d.threshold},{"flashing_brightness",d.brightness},{"buffer_select",d.buffer},
			{"fading_enabled",d.fading},{"fading_coefficient",d.blending},{"residual_enabled",d.residual},
			{"residual_alpha_scale",d.residual_alpha},{"audio_enabled",d.audio}};
	}
	void configure(const std::string& name,uint32_t value) {
		if(name=="factory_test"){
			auto* keyboard=emu.chipset.QueryInterface<IKeyboardAutomation>();
			check(value<=1 && keyboard && keyboard->SetDiagnostics(value!=0));
			return;
		}
		if(name=="hz"){
			check(value && value<=268435456);
			SetDebugClockHz(emu,value);
			return;
		}
		if(name=="cps"){
			const auto hz=DebugClockFromExponent(value);
			check(hz.has_value());
			SetDebugClockHz(emu,*hz);
			return;
		}
		using Control=HardwareDebugControl;
		if(name=="threshold") check(SetDebugHardware(emu,Control::Threshold,value));
		else if(name=="brightness") check(SetDebugHardware(emu,Control::Brightness,value/100.0));
		else if(name=="buffer") check(SetDebugHardware(emu,Control::Buffer,value));
		else if(name=="pd") check(SetDebugHardware(emu,Control::Pd,value));
		else if(name=="irq") check(SetDebugHardware(emu,Control::Irq,value));
		else check(false);
	}
	void reload() {
		std::string error;
		check(DebugReloadRom(emu,error));
	}
	J qr() {
		check(nx());
		const auto s=ReadDebugQr(emu);
		J history=J::array();
		auto bin=[](const std::string& text){return J::binary(std::vector<uint8_t>(text.begin(),text.end()));};
		for(const auto& h:s.History) history.push_back({h.Id,h.Version,bin(h.Data)});
		return {{"active",s.Active},{"complete",s.Complete},{"revision",s.Revision},{"version",s.Version},{"data",bin(s.Data)},
			{"current",s.RealCurrentPage},{"pages",s.RealTotalPages},{"partial",bin(s.RealCurrentPageData)},
			{"lengths",s.RealPageLengths},{"history",std::move(history)}};
	}
	J tree() {
		J rows=J::array();
		for (const auto& n:DebugSnapshotTree(emu))
			rows.push_back({n.Id,n.ParentId,n.Label,n.Timestamp,n.UncompressedStateSize,n.CompressedSize,n.PreviewSize});
		return rows;
	}
	J snapshot(const J& q,std::vector<uint8_t> preview={}) {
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
			WithSnapshotTree(emu,[&](SnapshotManager& tree){ tree.Import(in); });
			return true;
		}
		const auto id=number(4);
		return WithSnapshotTree(emu,[&](SnapshotManager& tree) -> J {
			const auto& nodes=tree.Nodes;
			auto it=std::find_if(nodes.begin(),nodes.end(),[id](auto& n){ return n.Id==id; });
			check((!id && (op=="snapshotSave" || op=="snapshotExport")) || it!=nodes.end());
			if(op=="snapshotPreview") return J::binary(it->PreviewPng);
			if(op=="snapshotExport"){
				check(q.size()==7);
				std::ostringstream out(std::ios::binary);
				tree.Export(out,id,q[5].get<bool>());
				auto bytes=std::move(out).str();
				check(bytes.size()<=limit);
				transfers[channel]={std::move(bytes),false};
				return transfers[channel].bytes.size();
			}
			if(op=="snapshotLoad"){
				RestoreDebugSnapshot(emu,tree,id);
				return true;
			}
			if(op=="snapshotDelete"){
				tree.DeleteNode(id);
				return true;
			}
			check(op=="snapshotSave" && q.size()==7 && q[5].is_string() && nodes.size()<100000);
			return SaveDebugSnapshot(emu,tree,id,q[5].get<std::string>(),false,std::move(preview));
		});
	}
};
}
