#pragma once

#include "Compiler.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <istream>
#include <sstream>
#include <string>
#include <vector>

namespace lcdb {

struct Diagnostic {
	enum class Severity { info, warning, error };
	Severity severity = Severity::info;
	int line = 0;
	std::string message;
};

struct Result {
	lc::CommandDatabase database;
	int commands = 0;
	int dataLabels = 0;
	int skipped = 0;
	int duplicates = 0;
	std::vector<Diagnostic> diagnostics;
};

inline std::string trim(std::string value) {
	const auto notSpace=[](unsigned char c){ return !std::isspace(c); };
	value.erase(value.begin(),std::find_if(value.begin(),value.end(),notSpace));
	value.erase(std::find_if(value.rbegin(),value.rend(),notSpace).base(),value.end());
	return value;
}

inline std::string stripComments(const std::string& line,bool& inBlock) {
	std::string result;
	for(size_t i=0;i<line.size();) {
		if(inBlock) {
			const auto end=line.find("*/",i);
			if(end==std::string::npos) return result;
			i=end+2;
			inBlock=false;
			continue;
		}
		if(line[i]=='#') break;
		if(i+1<line.size() && line[i]=='/' && line[i+1]=='*') {
			inBlock=true;
			i+=2;
			continue;
		}
		result.push_back(line[i++]);
	}
	return result;
}

inline Result parse(std::istream& input) {
	Result result;
	bool inBlock=false;
	std::string raw;
	int lineNumber=0;
	while(std::getline(input,raw)) {
		++lineNumber;
		if(lineNumber==1 && raw.size()>=3 &&
			static_cast<unsigned char>(raw[0])==0xef &&
			static_cast<unsigned char>(raw[1])==0xbb &&
			static_cast<unsigned char>(raw[2])==0xbf)
			raw.erase(0,3);
		const auto line=trim(stripComments(raw,inBlock));
		if(line.empty()) continue;

		std::istringstream row(line);
		std::string address,name;
		if(!(row>>address)) {
			++result.skipped;
			result.diagnostics.push_back({Diagnostic::Severity::warning,lineNumber,"missing address"});
			continue;
		}
		std::getline(row,name);
		name=trim(name);
		if(name.empty() || name.front()=='.') {
			++result.skipped;
			continue;
		}

		char* end=nullptr;
		const auto offset=address.size()>2 && address[0]=='0' && (address[1]=='x'||address[1]=='X') ? 2 : 0;
		const auto value=std::strtoul(address.c_str()+offset,&end,16);
		if(end==address.c_str()+offset || *end!='\0') {
			++result.skipped;
			result.diagnostics.push_back({Diagnostic::Severity::warning,lineNumber,"invalid address: "+address});
			continue;
		}
		try {
			if(name.starts_with("d_")) {
				result.database.addDataLabel(name.substr(2),static_cast<int>(value));
				++result.dataLabels;
			} else {
				result.database.addCommand(static_cast<int>(value),name);
				++result.commands;
			}
		} catch(const std::exception& error) {
			++result.skipped;
			++result.duplicates;
			result.diagnostics.push_back({Diagnostic::Severity::warning,lineNumber,error.what()});
		}
	}
	if(inBlock)
		result.diagnostics.push_back({Diagnostic::Severity::warning,lineNumber,"unterminated block comment"});
	return result;
}

}
