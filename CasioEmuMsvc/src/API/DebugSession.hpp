#pragma once
#include "CpuDebugger.hpp"
#include "CallRecorder.hpp"
#include "Core/VariableFormat.hpp"
#include "Disassembly.hpp"
#include "DebugStack.hpp"
#include "Chipset/MMU.hpp"
#include "Chipset/EPS6800Core/eps6800.h"
#include "Core/DebugEvents.hpp"
#include "Ext/LabelFile.h"
#include "Models.h"
#include "../../../McpPlugin/json.hpp"
#include <deque>
#include <stdexcept>

namespace casioemu {
// One owner per isolated native worker. No UI loop or polling is needed for
// breakpoint handling. All requests run between batches on the CPU thread.
class DebugSession {
	using J=nlohmann::json;
	Emulator& emu;
	Chipset& chip;
	Disassembly code;
	CallRecorder calls;
	struct Space { std::string name; size_t base,size; int bits; bool mapped; };
	std::vector<Space> spaces;
	std::vector<Label> labels;
	std::map<uint32_t,ExecutionBreakpoint> exec;
	std::map<std::pair<uint32_t,bool>,MemoryBreakpoint> memory;
	std::map<uint32_t,int> locks; // -1 tracks the live value
	std::deque<J> history;
	int compare=0, targetSP=0;
	int64_t until=-1;
	bool pendingMemory=false, tracing=false;
	unsigned capacity=1024;
	std::string reason;
	size_t recent=0;
	uint64_t sequence=0;
	bool nx() const { return !chip.t4x && !chip.epscpu; }
	static void require(bool ok) { if (!ok) throw std::invalid_argument("invalid"); }
	uint32_t pc() const {
		if (chip.t4x) return chip.t4x->ProgramCounter();
		if (chip.epscpu) return chip.epscpu->ProgramCounter();
		return (chip.cpu.reg_csr.raw<<16)|chip.cpu.reg_pc.raw;
	}
	bool matches(int sp) const {
		switch(compare) {
		case 1:return sp==targetSP;
		case 2:return sp!=targetSP;
		case 3:return sp>targetSP;
		case 4:return sp<targetSP;
		case 5:return sp>=targetSP;
		case 6:return sp<=targetSP;
		default:return false;
		}
	}
	void instruction(InstructionEventArgs& ev) {
		for (size_t i=0;i<recent && i<history.size();++i) history[history.size()-1-i]["pc"]=ev.pc_before;
		recent=0;
		auto lastPC=ev.pc_after;
		if (pendingMemory) reason="memory";
		else if (matches(chip.cpu.reg_sp.raw)) reason="register";
		else if (until==lastPC) reason="step";
		else {
			auto it=exec.find(lastPC);
			if (it==exec.end() || !it->second.enabled || ++it->second.hit_count<=it->second.skip_count) return;
			reason="execution";
		}
		ev.should_break=true;
		pendingMemory=false;
		until=-1;
	}
	void applyLock(MemoryEventArgs& ev) {
		auto it=locks.find(ev.offset);
		if (it!=locks.end() && it->second>=0) {
			ev.handled=true;
			ev.value=uint8_t(it->second);
		}
	}
	void access(MemoryEventArgs& ev,bool write) {
		if (!memory.empty()) {
			auto it=memory.find({ev.offset,write});
			if (it!=memory.end() && it->second.enabled) {
				auto& b=it->second;
				if (++b.hit_count>b.skip_count) {
					pendingMemory|=b.break_when_hit;
					J regs=J::object();
					for (auto& r:CpuDebugger(emu).snapshot().registers) regs[r.name]=r.value;
					if (history.size()>=512) history.pop_front();
					++recent;
					history.push_back({{"pc",0},{"address",ev.offset},{"write",write},{"value",write?J(ev.value):J(nullptr)},
						{"count",b.hit_count},{"stack",chip.cpu.GetBacktrace().substr(0,4096)},{"registers",std::move(regs)}});
				}
			}
		}
		applyLock(ev);
	}
	void addSpaces() {
		auto hw=emu.hardware_id;
		if (chip.t4x) {
			spaces={{"Registers",0,64,4,true},{"WRAM",256,1024,4,true},{"DRAM",4096,4096,8,true},{"Rom",0,chip.rom_data.size(),8,false}};
		} else if (auto* e=chip.epscpu) {
			spaces={{"Rom",0,e->RomWordCount()*2,8,false},{"Ram",0,e->DebugLinearMemorySize(),8,true},
				{"Regs",0,128,8,true},{"VRam",0,e->LcdRawSize(),8,false}};
			if (!chip.flash_data.empty()) spaces.push_back({"Flash",0x30000,chip.flash_data.size(),8,false});
		} else {
			spaces={{"Rom",0,chip.rom_data.size(),8,false},{"Ram",GetRamBaseAddr(hw),GetRamEditorSize(hw),8,true},{"All",0,0x100000,8,true}};
			if (hw==HW_FX_5800P) {
				spaces.push_back({"PRam",0x40000,0x8000,8,true});
				spaces.push_back({"Flash",0,chip.flash_data.size(),8,false});
			}
		}
	}
	uint8_t mapped(uint32_t a,int value=-1) {
		if (auto* t=chip.t4x) {
			if (value>=0) chip.WriteTiEditorMemory(a,uint8_t(value));
			return t->ReadDebugMemory(a);
		}
		if (auto* e=chip.epscpu) {
			if (value>=0) require(e->WriteDebugMemory(a,uint8_t(value)));
			return e->ReadDebugMemory(a);
		}
		auto* r=chip.mmu.DebugRegion(a);
		if (value>=0) {
			require(r && r->write && !r->description.starts_with("ROM/"));
			r->write(r,a,uint8_t(value));
			return uint8_t(value);
		}
		return r && r->read ? r->Peek(a) : 0;
	}
	uint8_t cell(const Space& s,uint32_t a,int value=-1) {
		if (s.mapped) return mapped(a,value);
		if (auto* t=chip.t4x) {
			if (value>=0) require(chip.WriteTiEditorCodeByte(a,uint8_t(value)));
			return t->ReadCodeByte(a);
		}
		if (auto* e=chip.epscpu) {
			if (s.name=="VRam") {
				if (value>=0) require(e->WriteLcdMemory(a,uint8_t(value)));
				return e->ReadLcdMemory(a);
			}
			uint16_t word=e->ReadCodeWord(a/2);
			if (value>=0) {
				word=uint16_t((a&1)?(word&0xff00)|value:(word&255)|(value<<8));
				require(e->WriteCodeWord(a/2,word));
				if (s.name=="Rom") e->WriteRomImageWord(chip.rom_data,a/2,word);
				else e->WriteFlashImageWord(chip.flash_data,(a-0x30000)/2,word);
			}
			return uint8_t((a&1)?word:word>>8);
		}
		auto& b=(s.name=="Rom"?chip.rom_data:chip.flash_data).at(a);
		if (value>=0) b=uint8_t(value);
		return b;
	}
	bool hasVariables() const {
		const auto hw=emu.hardware_id;
		return hw==HW_CLASSWIZ || hw==HW_CLASSWIZ_II || hw==HW_ES_PLUS;
	}
	J variables() {
		require(hasVariables());
		const auto hw=emu.hardware_id;
		const bool complex=mapped(GetModeOffset(hw))==0xc4;
		auto part=[&](uint32_t address) {
			std::string bytes(GetVariableSize(hw),0);
			for (auto& c:bytes) c=char(mapped(address++));
			return J::array({address-bytes.size(),BCD2Str(bytes.data(),hw),ConvHex(bytes.data(),bytes.size())});
		};
		J rows=J::array();
		for (const auto& v:GetVariableOffsets(hw)) {
			if (complex && std::string_view(v.Name)=="PreAns") continue;
			rows.push_back({v.Name,part(v.RealPartOffset),part(v.RealPartOffset+GetReImOffset(hw))});
		}
		if (hw==HW_CLASSWIZ_II) rows.push_back({"Theta",part(0xbdec),nullptr});
		return {{"complex",complex},{"rows",std::move(rows)}};
	}
	J directory(uint32_t at,uint32_t count) {
		require(emu.hardware_id==HW_FX_5800P);
		const bool root=at==0;
		const uint32_t stride=root?20:24;
		if (root) { at=0x40060; count=10; }
		require(at>=0x40000 && at<0x48000 && count<=(0x48000-at)/stride);
		auto word=[&](uint32_t a){
			uint32_t value=0;
			for (unsigned i=0;i<4;i++) value|=uint32_t(mapped(a+i))<<(8*i);
			return value;
		};
		J rows=J::array();
		for (uint32_t i=0;i<count;i++) {
			const auto a=at+stride*i;
			std::vector<uint8_t> name;
			for (unsigned k=0;k<11;k++) {
				const auto ch=mapped(a+k);
				if (!ch) break;
				name.push_back(ch);
			}
			if (name.empty()) continue;
			const auto ptr=word(a+12),length=word(a+16);
			const bool folder=ptr>0x40000;
			const auto address=folder?ptr:at+ptr;
			const bool valid=address<0x48000 && (!folder || length<=(0x48000-address)/24);
			rows.push_back({J::binary(std::move(name)),address,length,folder,valid});
		}
		return {{"at",at},{"rows",std::move(rows)}};
	}
	J stack() {
		J frames=J::array();
		for (auto& f:DebugStack(chip,[](uint32_t){return std::string{};})) {
			if (chip.epscpu) frames.push_back({f.ProgramCounter,nullptr,f.StackPointer,""});
			else if (chip.t4x) frames.push_back({f.ProgramCounter,f.LinkRegister,f.StackPointer,f.IsJump?"IRQ":"CALL"});
			else {
				auto lr=f.LinkRegisterPushed?f.LinkRegister:uint32_t((chip.cpu.reg_lcsr.raw<<16)|chip.cpu.reg_lr.raw);
				frames.push_back({f.ProgramCounter,lr,f.StackPointer,f.IsJump?"JMP":"CALL",f.Er0,f.Er2});
			}
		}
		return frames;
	}
	template<class F> auto other(F f) {
		if (chip.t4x) return f(*chip.t4x);
		require(chip.epscpu!=nullptr);
		return f(*chip.epscpu);
	}
	J execution() {
		J list=J::array();
		auto add=[&](auto b){list.push_back({b.address,b.enabled,b.skip_count,b.hit_count});};
		if (nx()) { for (auto& [a,b]:exec) add(b); }
		else for (auto b:other([](auto& c){return c.ExecutionBreakpointDetails();})) add(b);
		return list;
	}
	J points() {
		J list=J::array();
		auto add=[&](auto b){list.push_back({b.address,b.write,b.enabled,b.break_when_hit,b.compare_data,b.data,b.mask,b.skip_count,b.hit_count});};
		if (nx()) { for (auto& [a,b]:memory) add(b); }
		else for (auto b:other([](auto& c){return c.MemoryBreakpoints();})) add(b);
		return {{"memory",list},{"exec",execution()},{"compare",compare},{"target",targetSP}};
	}
	J watch() {
		J state={{"pc",pc()},{"stack",stack()},{"reason",reason},{"trace",tracing},{"capacity",capacity}};
		if (chip.t4x) {
			auto s=chip.t4x->Snapshot();
			state["mode"]=s.halted?"HALT":"RUN";
			state["pending"]=s.pending;
			state["instructions"]=s.instructions;
			state["cycles"]=s.cycles;
		} else if (chip.epscpu) {
			auto s=chip.epscpu->DebugSnapshot();
			state["instructions"]=s.instruction_count;
			state["cycles"]=s.cycle_count;
		} else {
			static const char* modes[]={"STOP","HALT","RUN","DEEP HALT","HALT-H"};
			state["mode"]=modes[chip.run_mode];
			state["sp"]=chip.cpu.reg_sp.raw;
		}
		return state;
	}
	void prepare() {
		if (!code.lines.empty()) return;
		code.prepare();
		for (auto& label:labels) code.symbols[label.address]=label.name;
	}
	void run(std::string action,uint32_t a) {
		require(emu.GetPaused());
		reason.clear();
		if (!nx()) {
			other([&](auto& c){
				if (action=="out") require(c.RequestStepOut());
				else if (action=="over") c.RequestStepOver();
				else if (action=="free") c.RequestContinue(false);
				else if (action=="to") {
					require(chip.t4x ? a<chip.rom_data.size()/2 : a<chip.epscpu->RomWordCount());
					c.RequestRunToAddress(a);
				}
				else throw std::invalid_argument("action");
			});
		} else if (action=="out") {
			auto dest=DebugReturnAddress(chip.cpu);
			require(dest && *dest!=0xffffff);
			until=*dest;
		} else {
			require(action=="over");
			prepare();
			auto i=code.index(pc());
			require(i<code.lines.size());
			if (!code.lines[i].text.starts_with("BL ")) {
				require(CpuDebugger(emu).step());
				if (reason.empty()) reason="step";
				return;
			}
			until=code.lines.at(i+1).pc;
		}
		emu.SetPaused(false);
	}
public:
	explicit DebugSession(Emulator& e):emu(e),chip(e.chipset),code(chip) {
		addSpaces();
		if (!chip.t4x) labels=parseFile(e.GetModelFilePath("labels.txt"));
		// These hook slots are private to this headless worker process.
		if (nx()) {
			on_instruction=[this](CPU&,InstructionEventArgs& ev){instruction(ev);};
			on_memory_read=[this](MMU&,MemoryEventArgs& ev){access(ev,false);};
			on_memory_write=[this](MMU&,MemoryEventArgs& ev){access(ev,true);};
		} else if (chip.epscpu) {
			on_eps_instruction=[this](InstructionEventArgs& ev){
				if (matches(ev.stack_pointer)) { reason="register"; ev.should_break=true; }
			};
			on_eps_memory_read=on_eps_memory_write=[this](MemoryEventArgs& ev){applyLock(ev);};
		}
	}
	~DebugSession() {
		if (nx()) {on_instruction={};on_memory_read={};on_memory_write={};}
		else if (chip.epscpu) {on_eps_instruction={};on_eps_memory_read={};on_eps_memory_write={};}
	}
	J position() const {
		J result={{"pc",pc()}};
		if (nx()) result["lr"]=(uint32_t(chip.cpu.reg_lcsr.raw)<<16)|chip.cpu.reg_lr.raw;
		return result;
	}
	void finishBatch() { calls.finishBatch(); }
	uint64_t version() const {return sequence;}
	void changed(std::string why="") {
		++sequence;
		if (!why.empty()) reason=why;
	}
	void stopped() {
		if (!nx()) {
			auto stop=other([](auto& c){return c.LastDebugStop();});
			if (stop.reason==DebugStopReason::ExecutionBreakpoint) reason="execution";
			else if (stop.reason==DebugStopReason::MemoryBreakpoint) reason="memory";
			else if (reason.empty()) reason="step";
		}
		changed();
	}
	void pause(bool paused) {
		until=-1;
		reason.clear();
		if (!nx()) other([&](auto& c){ if (paused) c.CancelDebugRun(); else c.RequestContinue(); });
		emu.SetPaused(paused);
		changed(paused?"pause":"");
	}
	void reset() {
		until=-1; pendingMemory=false; recent=0; code.invalidate(); changed("reset");
	}

	J request(const J& q) {
		const auto op=q.at(3).get<std::string>();
		auto num=[&](size_t i,uint32_t max=0xffffff) {
			require(i+1<q.size() && q.at(i).is_number_unsigned() && q[i]<=max);
			return q[i].get<uint32_t>();
		};
		auto flag=[&](size_t i){return q.at(i).get<bool>();};
		if (op=="caps") {
			J list=J::array();
			for (auto& s:spaces) if(s.size) list.push_back({s.name,s.base,s.size,s.bits,s.mapped});
			// SOLAR II has no supported Rop input area; keep its unusable Rop pages hidden.
			return {{"spaces",list},{"labels",!chip.t4x},{"locks",!chip.t4x},{"trace",!!chip.epscpu},
				{"hardware",true},{"snapshots",true},{"qr",nx()},
				{"rop",nx() && HasInputArea(emu.hardware_id)},
				{"ropCompiler",nx() && HasInputArea(emu.hardware_id)},
				{"variables",hasVariables()},{"bitmap",!chip.t4x},{"calls",true},{"files",emu.hardware_id==HW_FX_5800P},
				{"liveMemory",true},{"advanced",!nx()},{"unit",nx()? "byte":"word"}};
		}
		if (op=="variables") return variables();
		if (op=="files") return directory(num(4),num(5));
		if (op=="bitmap") {
			require(!chip.t4x);
			auto at=num(4,0xfffff);
			std::vector<uint8_t> data(num(5,131073));
			for (auto& byte:data) byte=mapped(at++ & 0xfffff);
			return J::binary(std::move(data));
		}
		auto filter=[&](size_t i)->std::optional<uint32_t>{
			if (q.at(i).is_null()) return std::nullopt;
			return num(i);
		};
		if (op=="calls") return calls.page(filter(4),num(5));
		if (op=="callStack") return calls.stack(num(4,UINT32_MAX),num(5),num(6));
		if (op=="callControl") {
			auto action=q.at(4).get<std::string>();
			if (action=="start") calls.start(filter(5),filter(6));
			else if (action=="stop") calls.stop();
			else if (action=="clear") calls.clear();
			else require(false);
			changed();
			return true;
		}
		if (op=="labels") {
			J rows=J::array();
			if (!chip.t4x) {
				for (auto& l:labels) rows.push_back({"Code",l.address,1,l.name});
				for (auto l:GetCommonMemLabels(emu.hardware_id)) rows.push_back({"Ram",l.start,l.length,l.desc});
				for (auto* r:chip.mmu.GetRegions()) rows.push_back({"SFR",r->base,r->size,r->description});
				// ePS owns its register file directly and has no project MMU regions.
				if (chip.epscpu) {
#define SFR(name) {REG_##name,#name}
					static constexpr std::pair<unsigned,const char*> registers[]={
					SFR(INDF0), SFR(FSR0), SFR(BSR), SFR(INDF1), SFR(FSR1),
					SFR(BSR1), SFR(STKPTR), SFR(PCL), SFR(PCM), SFR(PCH),
					SFR(ACC), SFR(TABPTRL), SFR(TABPTRM), SFR(TABPTRH), SFR(LCDDAT),
					SFR(STATUS), SFR(INDF2), SFR(FSR2), SFR(BSR2), SFR(CPUCON),
					SFR(POSTID), SFR(LCDARL), SFR(LCDARH), SFR(INTSTA), SFR(TR0CON),
					SFR(TRL0L), SFR(TRL0H), SFR(T0CL), SFR(T0CH), SFR(TR1CON),
					SFR(TRL1), SFR(TR2WCON), SFR(TRL2), SFR(LCDCON), SFR(STBCON),
					SFR(PORTA), SFR(PACON), SFR(DCRA), SFR(PAWAKE), SFR(PAINTEN),
					SFR(PAINTSTA), SFR(PORTB), SFR(PBCON), SFR(DCRB), SFR(PORTC),
					SFR(PCCON), SFR(DCRC), SFR(PORTD), SFR(PORTE), SFR(DCRDE),
					};
#undef SFR
					for (auto [addr,name]:registers) rows.push_back({"SFR",addr,1,name});
				}
			}
			return rows;
		}
		if (op=="watch") return watch();
		if (op=="points") return points();
		if (op=="code" || op=="find" || op=="export") {
			prepare();
			const auto& lines=code.lines;
			if (op=="find") {
				auto start=num(4);
				auto key=Disassembly::normalize(q.at(5).get<std::string>());
				bool hex=flag(6);
				if (!key.empty()) for (size_t i=0;i<lines.size();++i) {
					auto& l=lines[(i+start)%lines.size()];
					if (Disassembly::normalize(hex?l.bytes:l.text).find(key)!=std::string::npos) return l.pc;
				}
				return nullptr;
			}
			size_t index=num(4);
			if (op=="export") {
				std::ostringstream text;
				for (size_t i=index;i<lines.size() && i<index+4096;++i) {
					auto& l=lines[i];
					if (auto name=code.symbol(l.pc);!name.empty()) text<<name<<":\n";
					text<<std::hex<<std::uppercase<<l.pc<<"\t"<<l.bytes<<"\t"<<l.text<<"\n";
				}
				return {{"text",text.str()},{"total",lines.size()}};
			}
			if (flag(5)) {
				index=code.index(uint32_t(index));
				index=index>6?index-6:0;
			}
			if (index>=lines.size()) index=lines.size()>64?lines.size()-64:0;
			J rows=J::array();
			const size_t count=q.size()>7 ? num(6,512) : 96;
			for (size_t i=index;i<lines.size() && i<index+count;++i) {
				auto& l=lines[i];
				rows.push_back({l.pc,l.bytes,l.text,l.target,code.symbol(l.pc),code.symbol(l.target)});
			}
			return {{"rows",rows},{"index",index},{"total",lines.size()},{"breaks",execution()},{"pc",pc()},{"reason",reason}};
		}
		if (op=="memory" || op=="poke") {
			auto it=std::find_if(spaces.begin(),spaces.end(),[&](auto& s){return q.at(4)==s.name;});
			require(it!=spaces.end());
			auto& s=*it;
			auto a=num(5);
			require(a>=s.base && a<s.base+s.size);
			if (op=="poke") {
				cell(s,a,num(6,(1u<<s.bits)-1));
				if (!s.mapped) code.invalidate();
				changed();
				return true;
			}
			std::vector<uint8_t> data(std::min<size_t>(num(6,4096),s.base+s.size-a));
			for (auto& byte:data) byte=cell(s,a++);
			auto result=position();
			result["data"]=J::binary(std::move(data));
			if (nx() && s.mapped) {
				result["sp"]=chip.cpu.reg_sp.raw;
				if (HasInputArea(emu.hardware_id))
					result["cursor"]=GetInputAreaOffset(emu.hardware_id)+mapped(uint32_t(GetCursorOffset(emu.hardware_id)));
			}
			return result;
		}
		if (op=="locks" || op=="lock") {
			require(!chip.t4x);
			if (op=="lock") {
				auto a=num(4,nx()?0xfffff:chip.epscpu->DebugLinearMemorySize()-1);
				auto action=q.at(5).get<std::string>();
				if (action=="delete") locks.erase(a);
				else if (action=="track") locks[a]=-1;
				else if (action=="add") locks.try_emplace(a,-1);
				else {
					int v=num(6,255);
					if (action=="write") {
						require(locks.contains(a));
						if (locks[a]<0) mapped(a,v);
						else locks[a]=v;
					}
					else {require(action=="freeze"); locks[a]=v;}
				}
				changed();
			}
			J rows=J::array();
			for (auto [a,v]:locks) rows.push_back({a,v>=0?v:int(mapped(a)),v>=0});
			return rows;
		}
		if (op=="hits") {
			auto a=num(4); bool w=flag(5);
			J rows=J::array();
			if (nx()) {
				for (auto it=history.rbegin();it!=history.rend() && rows.size()<96;++it)
					if ((*it)["address"]==a && (*it)["write"]==w) rows.push_back(*it);
			} else {
				auto hits=other([&](auto& c){return c.MemoryBreakpointHits(a,w);});
				for (auto it=hits.rbegin();it!=hits.rend() && rows.size()<512;++it)
					rows.push_back({{"pc",it->program_counter},{"count",it->instruction_count},{"value",it->value}});
			}
			return rows;
		}
		if (op=="trace") {
			require(chip.epscpu!=nullptr);
			auto list=chip.epscpu->TraceBuffer();
			J rows=J::array();
			size_t offset=num(4);
			for (size_t i=offset;i<list.size() && i<offset+256;++i) {
				auto& f=list[list.size()-i-1];
				rows.push_back({f.instruction_count,f.cycle_count,f.program_counter,f.instruction,f.next_program_counter,f.accumulator,f.status});
			}
			return {{"rows",rows},{"total",list.size()}};
		}
		if (op=="run") run(q.at(4).get<std::string>(),num(5));
		else if (op=="record") {
			require(chip.epscpu!=nullptr);
			auto cap=num(5,65536); require(cap>0);
			tracing=flag(4); capacity=cap;
			chip.epscpu->SetTraceCapacity(cap);
			chip.epscpu->EnableTrace(tracing);
			if (flag(6)) chip.epscpu->ClearTrace();
		} else if (op=="exec") {
			uint32_t a=num(4,chip.t4x?65535:0xffffff);
			if (nx()) require(!(a&1) && a<(chip.flash_data.empty()?0x80000u:0x100000u));
			if (flag(5)) {
				if (nx()) exec.erase(a);
				else other([&](auto& c){c.RemoveExecutionBreakpoint(a);});
			} else {
				ExecutionBreakpoint b{a,flag(6),num(7)};
				if (nx()) {b.hit_count=exec[a].hit_count;exec[a]=b;}
				else other([&](auto& c){
					for (auto old:c.ExecutionBreakpointDetails()) if (old.address==a) b.hit_count=old.hit_count;
					require(c.ConfigureExecutionBreakpoint(b));
				});
			}
		} else if (op=="break") {
			auto a=num(4,0xfffff); bool w=flag(5);
			if (flag(6)) {
				if (nx()) memory.erase({a,w});
				else other([&](auto& c){c.RemoveMemoryBreakpoint(a,w);});
			} else {
				MemoryBreakpoint b{a,w,flag(7),flag(8),flag(9),uint8_t(num(10,255)),uint8_t(num(11,255)),num(12)};
				if (nx()) {
					require(!b.compare_data);
					auto& item=memory[{a,w}]; b.hit_count=item.hit_count; item=b;
				} else other([&](auto& c){require(c.AddMemoryBreakpoint(b));});
			}
		} else if (op=="compare") {
			require(!chip.t4x);
			auto mode=num(4,6);
			targetSP=num(5,nx()?65535:31);
			compare=mode;
		} else if (op=="clear") {
			history.clear();
			if (!nx()) other([](auto& c){c.ClearMemoryBreakpointHits();});
		} else throw std::invalid_argument("operation");
		changed();
		return true;
	}
};
}
