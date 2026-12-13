#pragma once
#include "BranchTarget.hpp"
#include "Chipset/Chipset.hpp"
#include "Chipset/T4xCore.hpp"
#include "Ext/U8Disas.h"
#include "Ext/ePSDisas.h"
#include <sstream>
#include <algorithm>
#include <cctype>

namespace casioemu {
// Cache instruction boundaries as well as text. Paging backwards by byte
// count would sometimes start on the second word of an instruction.
class Disassembly {
	Chipset& chip;
public:
	struct Line {
		uint32_t pc;
		std::string bytes, text;
		int target = -1;
	};
	std::vector<Line> lines;
	std::map<uint32_t,std::string> symbols;
	std::string symbol(uint32_t pc) const {
		auto it=symbols.find(pc);
		return it==symbols.end()?std::string{}:it->second;
	}
	explicit Disassembly(Chipset& c) : chip(c) {}
	void invalidate() { lines.clear(); symbols.clear(); }
	size_t index(uint32_t pc) const {
		auto it = std::lower_bound(lines.begin(),lines.end(),pc,[](const Line& l,uint32_t a){return l.pc<a;});
		return size_t(it-lines.begin());
	}
	void prepare() {
		if (!lines.empty()) return;
		char bytes[24];
		if (auto* t = chip.t4x) {
			for (uint32_t i=0;i<chip.rom_data.size()/2 && i<65536;++i) {
				auto text = t->Disassemble(uint16_t(i));
				uint16_t target;
				lines.push_back({i,text.substr(6,4),text.substr(13),t->BranchTarget(uint16_t(i),target)?int(target):-1});
			}
		} else if (auto* e=chip.epscpu) {
			symbols={{0,"reset"},{2,"paint"},{4,"reserved_04"},{6,"reserved_06"},{8,"tmrxi"},{10,"reserved_0a"},{16,"test"}};
			const auto words=e->RomWordCount();
			for (uint32_t i=0;i<words;++i) {
				auto a=e->ReadCodeWord(i), b=e->ReadCodeWord(i+1);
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
				lines.push_back({i,bytes,text,Eps6800BranchTarget(*e,i,a,target)?int(target):-1});
				if (lines.back().target>=0 && target<words && !symbols.contains(target)) {
					snprintf(bytes,sizeof(bytes),"loc_%04X",target);
					symbols[target]=bytes;
				}
				if (wide) ++i;
			}
		} else {
			const size_t limit=chip.flash_data.empty()?0x80000:0x100000;
			std::vector<uint8_t> image(limit+256,255);
			if (limit>0x80000) std::copy_n(chip.flash_data.begin(),std::min<size_t>(0x80000,chip.flash_data.size()),image.begin()+0x80000);
			std::copy_n(chip.rom_data.begin(),std::min<size_t>(0x5e000,chip.rom_data.size()),image.begin());
			if (chip.rom_data.size()>=0x60000)
				std::copy_n(chip.rom_data.begin()+0x5e000,0x2000,image.begin()+0x70000);
			auto* p=image.data();
			std::ostringstream out;
			p_labels.clear();
			while (p<image.data()+limit) {
				auto* start=p;
				uint32_t pc=uint32_t(p-image.data());
				out.str(""); out.clear();
				decode(out,p,pc);
				if (p<=start) break;
				auto text=out.str();
				while (!text.empty() && (text.back()=='\n' || text.back()=='\r')) text.pop_back();
				snprintf(bytes,sizeof(bytes),p-start==4?"%04X %04X":"%04X",start[0]+256*start[1],start[2]+256*start[3]);
				int target=text.size()>9 && text[8]=='$' ? int(strtol(text.c_str()+9,nullptr,16)) : -1;
				lines.push_back({pc,bytes,std::move(text),target});
			}
			uint32_t function=0;
			for (auto [addr,entry]:p_labels) {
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
