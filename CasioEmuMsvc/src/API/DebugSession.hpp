#pragma once
#include "CpuDebugger.hpp"
#include "DebugMemory.hpp"
#include "ExecutionTools.hpp"
#include "Core/Directory5800.hpp"
#include "CallRecorder.hpp"
#include "DebugVariables.hpp"
#include "DebugHardware.hpp"
#include "Disassembly.hpp"
#include "DebugStack.hpp"
#include "Chipset/MMU.hpp"
#include "Chipset/EPS6800Core/eps6800.h"
#include "Core/DebugEvents.hpp"
#include "Ext/LabelFile.h"
#include "Models.h"
#include "Platform/Clock.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <array>
#include <deque>
#include <set>
#include <stdexcept>

namespace casioemu {
// One owner per isolated native worker. No UI loop or polling is needed for
// breakpoint handling. All requests run between batches on the CPU thread.
class DebugSession {
	using J=nlohmann::json;
	Emulator& emu;
	Chipset& chip;
	Disassembly code;
	std::set<uint64_t> codeUsers;
	uint64_t codeIdleAt=0;
	DebugExecution& executionTools;
	CallRecorder& calls;
	std::array<DebugConnection,3> connections;
	using Space = DebugMemorySpace;
	std::vector<Space> spaces;
	std::vector<Label> labels;
	DebugVariableCache variableCache;
	uint64_t sequence=0;
	bool nx() const { return executionTools.IsNx(); }
	static void require(bool ok) { if (!ok) throw std::invalid_argument("invalid"); }
	uint32_t pc() const { return executionTools.Pc(); }
	uint8_t mapped(uint32_t a,int value=-1) {
		if (value>=0) require(EditDebugByte(chip,a,uint8_t(value)));
		return PeekDebugByte(chip,a);
	}
	uint8_t cell(const Space& s,uint32_t a,int value=-1) {
		if (s.mapped) return mapped(a,value);
		if (auto* t=chip.t4x) {
			if (value>=0) require(chip.WriteTiEditorCodeByte(a,uint8_t(value)));
			return t->ReadCodeByte(a);
		}
		if (auto* e=chip.epscpu) {
			if (std::string_view(s.name)=="VRam") {
				if (value>=0) require(e->WriteLcdMemory(a,uint8_t(value)));
				return e->ReadLcdMemory(a);
			}
			if (value>=0) require(EditEpsCodeByte(chip,a,uint8_t(value),std::string_view(s.name)=="Flash",
					DebugCodeByteOrder::HighByteFirst,true));
			return PeekEpsCodeByte(*e,a);
		}
		auto& b=(std::string_view(s.name)=="Rom"?chip.rom_data:chip.flash_data).at(a);
		if (value>=0) b=uint8_t(value);
		return b;
	}
	bool hasVariables() const { return HasDebugVariables(emu.hardware_id); }
	J variables() {
		require(hasVariables());
		auto table=ReadDebugVariables(emu,&variableCache);
		auto part=[](const DebugVariablePart& p) { return J::array({p.address,p.value,p.hex}); };
		J rows=J::array();
		for (const auto& row:table.rows) rows.push_back({row.name,part(row.real),row.imaginary?part(*row.imaginary):J(nullptr)});
		return {{"complex",table.complex},{"rows",std::move(rows)}};
	}
	J callPage(std::optional<uint32_t> pc,size_t offset) const {
		J rows=J::array();
		const auto count=calls.count(pc);
		for (size_t i=offset;i<count && i<offset+256;++i) {
			if (pc) {
				const auto& c=calls.call(*pc,i);
				rows.push_back({c.lr,c.xr0});
			} else {
				auto group=calls.group(i);
				rows.push_back({group.pc,group.count});
			}
		}
		auto status=calls.status();
		return {{"epoch",status.epoch},{"active",status.active},{"full",status.full},
			{"total",status.total},{"count",count},
			{"caller",status.caller?J(*status.caller):J(nullptr)},
			{"callee",status.callee?J(*status.callee):J(nullptr)},{"rows",std::move(rows)}};
	}
	J directory(uint32_t at,uint32_t count) {
		require(emu.hardware_id==HW_FX_5800P);
		auto result=ReadFx5800Directory(at,count,[this](uint32_t a){ return PeekDebugByte(chip,a); });
		require(result.has_value());
		J rows=J::array();
		for (const auto& entry : result->entries) {
			std::vector<uint8_t> name(entry.name.begin(),entry.name.end());
			rows.push_back({J::binary(std::move(name)),entry.address,entry.count,entry.folder,entry.valid});
		}
		return {{"at",result->address},{"rows",std::move(rows)}};
	}
	J stack(const Eps6800DebugSnapshot* eps=nullptr) {
		J frames=J::array();
		for (auto& f:DebugStack(chip,[](uint32_t){return std::string{};},eps)) {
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
		for (const auto& b:executionTools.ExecutionPoints())
			list.push_back({b.address,b.enabled,b.skip_count,b.hit_count});
		return list;
	}
	J points() {
		J list=J::array();
		for (const auto& b:executionTools.MemoryPoints())
			list.push_back({b.address,b.write,b.enabled,b.break_when_hit,b.compare_data,b.data,b.mask,b.skip_count,b.hit_count});
		const auto [compare,target]=executionTools.StackCompare();
		return {{"memory",list},{"exec",execution()},{"compare",compare},{"target",target}};
	}
	J watch(DebugSample* sample=nullptr) {
		DebugSample local(chip);
		auto& current=sample?*sample:local;
		const auto* ti=chip.t4x?&current.ti():nullptr;
		const auto* eps=chip.epscpu?&current.eps():nullptr;
		const auto trace=executionTools.TraceSettings();
		J state={{"pc",eps?eps->program_counter:ti?ti->pc:pc()},{"stack",stack(eps)},
			{"reason",executionTools.Reason()},{"trace",trace.enabled},{"capacity",trace.capacity}};
		if (ti) {
			state["mode"]=ti->halted?"HALT":"RUN";
			state["pending"]=ti->pending;
			state["instructions"]=ti->instructions;
			state["cycles"]=ti->cycles;
		} else if (eps) {
			state["instructions"]=eps->instruction_count;
			state["cycles"]=eps->cycle_count;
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
	void run(const std::string& action,uint32_t a) {
		if (action=="out") require(executionTools.Run(DebugRun::StepOut));
		else if (action=="over") require(executionTools.Run(DebugRun::StepOver));
		else if (!nx() && action=="to") require(executionTools.Run(DebugRun::RunTo,a));
		else if (!nx() && action=="free") require(executionTools.Run(DebugRun::FreeRun));
		else throw std::invalid_argument("action");
	}
public:
	uint8_t memoryByte(uint32_t address,int value=-1) {
		require(address<0x100000 && value>=-1 && value<=255);
		auto result=mapped(address,value);
		if (value>=0) changed();
		return result;
	}
	explicit DebugSession(Emulator& e):emu(e),chip(e.chipset),code(chip),executionTools(DebuggerFor(e)),calls(executionTools.Recorder()) {
		spaces=DebugMemorySpaces(emu);
		if (!chip.t4x) labels=parseFile(e.GetModelFilePath("labels.txt"));
		connections[0]=emu.debugEvents.rom_changed.Subscribe([this] { code.invalidate(); changed(); });
		connections[1]=emu.debugEvents.reset.Subscribe([this](Chipset&) { reset(); });
		connections[2]=emu.debugEvents.state_restored.Subscribe([this] { reset(); });
	}
	J position() const {
		J result={{"pc",pc()}};
		if (nx()) result["lr"]=(uint32_t(chip.cpu.reg_lcsr.raw)<<16)|chip.cpu.reg_lr.raw;
		return result;
	}
	void finishBatch() {
		// Short MCP/other service transactions often request adjacent code
		// pages in succession. Retire inactive caches after a brief grace,
		// without rebuilding the whole disassembly for each directed RPC.
		if (codeIdleAt && platform::Milliseconds()>=codeIdleAt) {
			codeIdleAt=0;
			code=Disassembly(chip);
		}
	}
	uint64_t version() const {return sequence;}
	void changed() { ++sequence; }
	void stopped() { executionTools.OnStop(); changed(); }
	void pause(bool paused) {
		if (paused) executionTools.Pause(); else executionTools.Run(DebugRun::Continue);
		changed();
	}
	void reset() { code.invalidate(); changed(); }

	// All code requests and disconnects are serialized on the CPU thread.
	// A folded panel keeps its channel until close or transport detach.
	bool releaseCode(uint64_t channel) {
		if (!codeUsers.erase(channel) || !codeUsers.empty()) return false;
		// invalidate() alone would retain the instruction vector's capacity.
		codeIdleAt=0;
		code=Disassembly(chip);
		return true;
	}
	void detachCode(uint64_t channel) {
		if (codeUsers.erase(channel) && codeUsers.empty())
			codeIdleAt=platform::Milliseconds()+1500;
	}

	J request(const J& q,DebugSample* sample=nullptr) {
		const auto op=q.at(3).get<std::string>();
		auto num=[&](size_t i,uint32_t max=0xffffff) {
			require(i+1<q.size() && q.at(i).is_number_unsigned() && q[i]<=max);
			return q[i].get<uint32_t>();
		};
		auto flag=[&](size_t i){return q.at(i).get<bool>();};
		if (op=="caps") {
			J list=J::array();
			for (auto& s:spaces) if(s.size) list.push_back({s.name,s.base,s.size,s.bits,s.mapped});
			J codeMap=J::array();
			for(const auto& range:DebugCodeImageRanges(emu,spaces))
				codeMap.push_back({range.storage==CodeStorage::Rom?"Rom":"Flash",
					range.codeByte/range.addressBytes,range.memoryByte,range.byteLength,range.addressBytes});
			using namespace debug_constraints;
			auto bounds=[](auto range){return J::array({range.min,range.max});};
			J limits={{"clockExponent",bounds(clockExponent)},{"clockHz",bounds(clockHz)}};
			if(HasNxDeviceControls(emu))
				limits["nx"]={{"threshold",bounds(threshold)},{"brightness",bounds(brightness)},
					{"brightnessScale",brightnessScale},{"buffer",bounds(buffer)},
					{"pd",bounds(pd)},{"irq",bounds(irq)}};
			if(!chip.t4x)limits["bitmap"]={{"addressMask",bitmapAddressMask},{"maxBytes",bitmapMaxBytes}};
			if(chip.epscpu)limits["traceCapacity"]=bounds(traceRequestCapacity);
			// SOLAR II has no supported Rop input area; keep its unusable Rop pages hidden.
			return {{"spaces",list},{"labels",!chip.t4x},{"locks",!chip.t4x},{"trace",!!chip.epscpu},
				{"architecture",CpuDebugger(emu).Architecture()},{"codeMap",std::move(codeMap)},{"limits",std::move(limits)},
				{"hardware",true},{"snapshots",true},{"qr",SupportsDebugQr(emu.hardware_id)},
				{"rop",nx() && HasInputArea(emu.hardware_id)},
				{"ropCompiler",nx() && HasInputArea(emu.hardware_id)},
				{"variables",hasVariables()},{"bitmap",!chip.t4x},{"calls",true},{"files",emu.hardware_id==HW_FX_5800P},
				{"liveMemory",true},{"advanced",!nx()},{"unit",nx()? "byte":"word"}};
		}
		if (op=="variables") return variables();
		if (op=="files") return directory(num(4),num(5));
		if (op=="bitmap") {
			require(!chip.t4x);
			auto at=num(4,kBitmapAddressMask);
			return J::binary(PeekDebugBitmap(emu,at,num(5,kMaxDebugBitmapBytes)));
		}
		auto filter=[&](size_t i)->std::optional<uint32_t>{
			if (q.at(i).is_null()) return std::nullopt;
			return num(i);
		};
		if (op=="calls") return callPage(filter(4),num(5));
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
		if (op=="watch") return watch(sample);
		if (op=="points") return points();
		if (op=="releaseCode") return releaseCode(q.back().get<uint64_t>());
		if (op=="code" || op=="find" || op=="export") {
			codeUsers.insert(q.back().get<uint64_t>());
			codeIdleAt=0;
			prepare();
			const auto& lines=code.lines;
			if (op=="find") {
				size_t start=num(4);
				if (q.size()>8 && flag(7)) start=code.indexAfter(static_cast<uint32_t>(start));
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
					text<<std::hex<<std::uppercase<<l.pc<<"\t"<<l.bytes<<"\t"<<code.present(l)<<"\n";
				}
				return {{"text",text.str()},{"total",lines.size()}};
			}
			if (flag(5)) {
				index=code.index(uint32_t(index));
				index=index>6?index-6:0;
			}
			if (index>=lines.size()) index=lines.size()>64?lines.size()-64:0;
			J rows=J::array(), display=J::array();
			const bool present=q.size()>8 && flag(7);
			const size_t count=q.size()>7 ? num(6,512) : 96;
			for (size_t i=index;i<lines.size() && i<index+count;++i) {
				auto& l=lines[i];
				rows.push_back({l.pc,l.bytes,l.text,l.target,code.symbol(l.pc),code.symbol(l.target)});
				if (present) display.push_back(code.present(l));
			}
			J result={{"rows",std::move(rows)},{"index",index},{"total",lines.size()},
				{"breaks",execution()},{"pc",pc()},{"reason",executionTools.Reason()}};
			if (present) {
				result["display"]=std::move(display);
				// Seed the viewport with labels before the first returned instruction.
				std::string global,local;
				if (index<lines.size()) {
					auto it=code.symbols.lower_bound(lines[index].pc);
					while (it!=code.symbols.begin()) {
						const auto& [addr,name]=*--it;
						const auto pos=code.index(addr);
						if (name.empty() || pos>=lines.size() || lines[pos].pc!=addr) continue;
						if (name.front()!='.') { global=name; break; }
						if (local.empty()) local=name;
					}
				}
				result["scope"]={global,local};
			}
			return result;
		}
		if (op=="clearPoints") {
			if (q.at(4)=="exec") executionTools.ClearExecution();
			else if (q.at(4)=="memory") {
				for (const auto& b:executionTools.MemoryPoints()) executionTools.RemoveMemory(b.address,b.write);
			} else if (q.at(4)=="locks") executionTools.ClearWatches();
			else require(false);
			changed();
			return true;
		}
		if (op=="readCode" || op=="writeBlock") {
			// Logical code bytes are little endian, independent of the ePS editor view.
			const bool reading=op=="readCode";
			const auto name=q.at(4).get<std::string>();
			const bool logical=name=="Code";
			auto it=std::find_if(spaces.begin(),spaces.end(),[&](auto& s){return (logical?"Rom":name)==s.name;});
			require(it!=spaces.end());
			auto at=num(5);
			if (reading) at&=~1u;
			const auto size=reading?num(6,32768)*2:q.at(6).size();
			// "Code" is the existing logical MCP code space. The two
			// physical editor panes must not truncate its Flash coverage.
			const auto limit=logical && nx()?kNxCodeAddressBytes:
				logical && chip.epscpu?chip.epscpu->RomWordCount()*2:it->base+it->size;
			require(at>=it->base && uint64_t(at)+size<=limit);
			if (reading) {
				J words=J::array();
				for (size_t i=0;i<size;i+=2) {
					const auto a=uint32_t(at+i);
					words.push_back(chip.t4x?chip.t4x->CodeWord(uint16_t(a/2)):
						chip.epscpu?chip.epscpu->ReadCodeWord(a/2):chip.mmu.ReadCode(a));
				}
				return words;
			}
			const auto& data=q.at(6);
			require(data.is_array() && size && size<=65536);
			for (const auto& byte:data) require(byte.is_number_unsigned() && byte<(1u<<it->bits));
			// A logical nX write follows the same live program mapping as ReadCode.
			// Validate every byte before changing any image; raw Rom/Flash editor
			// writes still address their own storage directly.
			if(logical && nx())
				for(size_t i=0;i<size;++i)require(chip.mmu.ResolveCodeImage(at+i).backed());
			if (!it->mapped) code.invalidate();
			changed();
			for (const auto& byte:data) {
				if (logical && nx()) {
					const auto destination=chip.mmu.ResolveCodeImage(at);
					auto& image=destination.storage==CodeStorage::Rom?chip.rom_data:chip.flash_data;
					image[destination.offset]=byte.get<uint8_t>();
				} else if (logical && chip.epscpu) {
					const bool flash=at>=kEpsFlashBaseByte && at-kEpsFlashBaseByte<chip.flash_data.size();
					require(EditEpsCodeByte(chip,at,byte,flash,DebugCodeByteOrder::LowByteFirst,false));
				} else cell(*it,at,byte.get<int>());
				++at;
			}
			return size;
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
			if (s.mapped) PeekDebugBytes(chip,a,data);
			else if (auto* e=chip.epscpu) {
				if (std::string_view(s.name)=="VRam") e->ReadLcdMemoryBlock(a,data);
				else e->ReadDebugCodeBytes(a,data);
			} else {
				for(auto& byte:data)byte=cell(s,a++);
			}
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
				using Action=DebugWatchAction;
				if (action=="delete") executionTools.Watch(a,Action::Delete);
				else if (action=="track") require(executionTools.Watch(a,Action::Track));
				else if (action=="add") require(executionTools.Watch(a,Action::Add));
				else if (action=="write") require(executionTools.Watch(a,Action::Write,uint8_t(num(6,255))));
				else {
					require(action=="freeze");
					require(executionTools.Watch(a,Action::Freeze,uint8_t(num(6,255))));
				}
				changed();
			}
			J rows=J::array();
			for (const auto& w:executionTools.Watches()) rows.push_back({w.address,w.value,w.locked});
			return rows;
		}
		if (op=="hits") {
			auto a=num(4); bool w=flag(5);
			J rows=J::array();
			if (nx()) {
				for (const auto& hit:executionTools.NxHits(a,w,96)) {
					J regs=J::object();
					for (const auto& reg:hit.registers) regs[reg.name]=reg.value;
					rows.push_back({{"pc",hit.pc},{"address",hit.address},{"write",w},{"value",w?J(hit.value):J(nullptr)},
						{"count",hit.count},{"stack",hit.stack},{"registers",std::move(regs)}});
				}
			} else {
				auto hits=executionTools.CoreHits(a,w);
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
			auto cap=num(5,debug_constraints::traceRequestCapacity.max);
			require(cap>=debug_constraints::traceRequestCapacity.min);
			require(executionTools.ConfigureTrace(flag(4),cap,flag(6)));
		} else if (op=="exec") {
			uint32_t a=num(4,chip.t4x?65535:0xffffff);
			if (nx()) require(executionTools.ValidExecutionAddress(a));
			if (flag(5)) executionTools.RemoveExecution(a);
			else require(executionTools.Configure(ExecutionBreakpoint{a,flag(6),num(7,UINT32_MAX)}));
		} else if (op=="break") {
			auto a=num(4,0xfffff); bool w=flag(5);
			if (flag(6)) executionTools.RemoveMemory(a,w);
			else require(executionTools.Configure(MemoryBreakpoint{a,w,flag(7),flag(8),flag(9),
				uint8_t(num(10,255)),uint8_t(num(11,255)),num(12,UINT32_MAX)}));
		} else if (op=="compare") {
			require(!chip.t4x);
			require(executionTools.CompareStack(uint8_t(num(4,6)),num(5,nx()?65535:31)));
		} else if (op=="clear") {
			// Legacy clients send only the operation (plus the worker channel).
			if (q.size()==5) executionTools.ClearHits();
			else {
				require(q.size()==7);
				const auto address=num(4,0xfffff);
				require(q.at(5).is_boolean());
				executionTools.ClearHits(address,flag(5));
			}
		} else throw std::invalid_argument("operation");
		changed();
		return true;
	}
};
}
