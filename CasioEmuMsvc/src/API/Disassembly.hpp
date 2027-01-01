#pragma once
#include "BranchTarget.hpp"
#include "DisassemblyPresentation.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/CodeAddressMap.hpp"
#include "Chipset/T4xCore.hpp"
#include "Emulator.hpp"
#include "Ext/U8Disas.h"
#include "Ext/ePSDisas.h"
#include <sstream>
#include <algorithm>
#include <cctype>

namespace casioemu {
// Cache instruction boundaries as well as text. Paging backwards by byte
// count would sometimes start on the second word of an instruction.
class Disassembly {
	Chipset* chip = nullptr;
public:
	using Architecture = DisassemblyArchitecture;
	struct Source {
		Architecture arch;
		std::vector<uint8_t> rom, flash;
		std::vector<uint16_t> words;
		HardwareId hardware=HW_CLASSWIZ_II;
	};
	static Source Capture(Chipset& chip) {
		if (chip.t4x) return {Architecture::T4x,chip.rom_data,{},{}};
		if (auto* eps=chip.epscpu) {
			std::vector<uint16_t> words(eps->RomWordCount()+1);
			for (size_t i=0;i<words.size();++i) words[i]=eps->ReadCodeWord(static_cast<uint32_t>(i));
			return {Architecture::Eps,{},{},std::move(words)};
		}
		return {Architecture::Nx,chip.rom_data,chip.flash_data,{},chip.emulator.hardware_id};
	}
	struct Line {
		uint32_t pc;
		std::string bytes, text;
		int target = -1;
	};
	Architecture architecture=Architecture::Nx;
	std::vector<Line> lines;
	std::map<uint32_t,std::string> symbols;
	std::string symbol(uint32_t pc) const {
		auto it=symbols.find(pc);
		return it==symbols.end()?std::string{}:it->second;
	}
	std::string present(const Line& line) const {
		return PresentInstruction(architecture,line.text,line.target,line.target<0?std::string{}:symbol(line.target));
	}
	explicit Disassembly(Chipset& c) : chip(&c) {}
	explicit Disassembly(const Source& source) { build(source); }
	void invalidate() { lines.clear(); symbols.clear(); }
	size_t index(uint32_t pc) const {
		auto it = std::lower_bound(lines.begin(),lines.end(),pc,[](const Line& l,uint32_t a){return l.pc<a;});
		return size_t(it-lines.begin());
	}
	size_t indexAfter(uint32_t pc) const {
		auto it=std::upper_bound(lines.begin(),lines.end(),pc,[](uint32_t a,const Line& l){return a<l.pc;});
		return size_t(it-lines.begin());
	}
	void prepare() { if (lines.empty() && chip) build(Capture(*chip)); }
	void build(const Source& source) {
		architecture=source.arch;
		char bytes[24];
		if (source.arch==Architecture::T4x) {
			T4xCore t;
			if (!t.LoadRom(source.rom)) return;
			for (uint32_t i=0;i<source.rom.size()/2 && i<65536;++i) {
				auto text = t.Disassemble(uint16_t(i));
				uint16_t target;
				lines.push_back({i,text.substr(6,4),text.substr(13),t.BranchTarget(uint16_t(i),target)?int(target):-1});
			}
		} else if (source.arch==Architecture::Eps) {
			symbols={{0,"reset"},{2,"paint"},{4,"reserved_04"},{6,"reserved_06"},{8,"tmrxi"},{10,"reserved_0a"},{16,"test"}};
			const size_t words=source.words.empty()?0:source.words.size()-1;
			auto read=[&](uint32_t at){return source.words.at(at);};
			for (uint32_t i=0;i<words;++i) {
				auto a=read(i), b=read(i+1);
				char pair[8];
				for (int k=0;k<4;++k) {
					pair[k]=(a>>(12-4*k))&15;
					pair[k+4]=(b>>(12-4*k))&15;
				}
				bool wide=false;
				auto* raw=decodeeps(pair,0,wide);
				std::string text(raw);
				free(raw);
				if (i>=12 && i<=15) { text="<Code Option>"; wide=false; }
				snprintf(bytes,sizeof(bytes),wide?"%04X %04X":"%04X",a,b);
				uint32_t target;
				lines.push_back({i,bytes,text,Eps6800BranchTargetFrom(read,i,a,target)?int(target):-1});
				if (lines.back().target>=0 && target<words && !symbols.contains(target)) {
					snprintf(bytes,sizeof(bytes),"loc_%04X",target);
					symbols[target]=bytes;
				}
				if (wide) ++i;
			}
		} else {
			const size_t limit=NxCanonicalCodeBytes(source.flash.size());
			std::vector<uint8_t> image(limit+256,255);
			for (const auto& range:NxCodeImageRanges(source.hardware,source.rom.size(),source.flash.size())) {
				const auto& backing=range.storage==CodeStorage::Rom?source.rom:source.flash;
				std::copy_n(backing.data()+range.memoryByte,range.byteLength,image.data()+range.codeByte);
			}
			auto* p=image.data();
			std::ostringstream out;
			std::map<int,bool> labels;
			lines.reserve(limit/2);
			while (p<image.data()+limit) {
				auto* start=p;
				uint32_t pc=uint32_t(p-image.data());
				out.str(""); out.clear();
				decode(out,p,pc,labels);
				if (p<=start) break;
				auto text=out.str();
				while (!text.empty() && (text.back()=='\n' || text.back()=='\r')) text.pop_back();
				if (p-start==4) snprintf(bytes,sizeof(bytes),"%04X %04X",start[0]+256*start[1],start[2]+256*start[3]);
				else if (p-start==2) snprintf(bytes,sizeof(bytes),"%04X",start[0]+256*start[1]);
				else bytes[0]=0;
				int target=text.size()>9 && text[8]=='$' ? int(strtol(text.c_str()+9,nullptr,16)) : -1;
				lines.push_back({pc,bytes,std::move(text),target});
			}
			uint32_t function=0;
			for (auto [addr,entry]:labels) {
				if (entry) function=addr;
				snprintf(bytes,sizeof(bytes),entry?"f_%x":".l_%x",entry?addr:addr-function);
				symbols[addr]=bytes;
			}
		}
	}
	static std::string normalize(std::string s) {
		std::erase_if(s,[](unsigned char c){return std::isspace(c);});
		for (auto& c:s) c=char(std::toupper((unsigned char)c));
		return s;
	}
};
}
