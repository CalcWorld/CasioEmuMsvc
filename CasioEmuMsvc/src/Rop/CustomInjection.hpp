#pragma once
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace casioemu::rop {
struct InjectionPair {
	std::string address;
	uint32_t addr_value{};
	std::vector<uint8_t> data_bytes;
};
struct CustomInjection {
	std::string name;
	std::vector<InjectionPair> pairs;
};
struct ParseError {
	size_t line;
	const char* expected;
};

// Parse into a temporary list so a partial editor save cannot replace working entries.
class InjectionParser {
	std::string_view rest;
	size_t line=1;
	bool take(char ch) {
		if (rest.empty() || rest.front()!=ch) return false;
		rest.remove_prefix(1);
		if (ch=='\n') ++line;
		return true;
	}
	void skip() {
		while (!rest.empty()) {
			if (take('#')) rest.remove_prefix(std::min(rest.size(),rest.find('\n')));
			else if (!take(' ') && !take('\t') && !take('\r') && !take('\n')) break;
		}
	}
	void expect(char ch,const char* token) {
		skip();
		if (!take(ch)) throw ParseError{line,token};
	}
	static int hex(char c) {
		if (c>='0' && c<='9') return c-'0';
		if (c>='a' && c<='f') return c-'a'+10;
		if (c>='A' && c<='F') return c-'A'+10;
		return -1;
	}
	InjectionPair pair() {
		InjectionPair result;
		const auto start=rest;
		if (rest.starts_with("0x") || rest.starts_with("0X")) rest.remove_prefix(2);
		const auto end=rest.data()+rest.size();
		const auto [ptr,err]=std::from_chars(rest.data(),end,result.addr_value,16);
		if (err!=std::errc{}) throw ParseError{line,"address"};
		rest.remove_prefix(ptr-rest.data());
		result.address=start.substr(0,start.size()-rest.size());
		expect('=',"=");
		expect('"',"\"");
		int high=-1;
		for (;;) {
			skip();
			if (take('"')) {
				if (high>=0 || result.data_bytes.empty()) throw ParseError{line,"byte"};
				return result;
			}
			if (rest.empty()) throw ParseError{line,"\""};
			const int digit=hex(rest.front());
			if (digit<0) throw ParseError{line,"byte"};
			rest.remove_prefix(1);
			if (high<0) high=digit;
			else {
				if (result.data_bytes.size()==65536) throw ParseError{line,"size"};
				result.data_bytes.push_back(static_cast<uint8_t>(high*16+digit));
				high=-1;
			}
		}
	}
public:
	explicit InjectionParser(std::string_view text):rest(text) {}
	std::vector<CustomInjection> parse() {
		std::vector<CustomInjection> entries;
		if (rest.starts_with("\xEF\xBB\xBF")) rest.remove_prefix(3);
		skip();
		while (!rest.empty()) {
			CustomInjection entry;
			while (!rest.empty()) {
				const char c=rest.front();
				if (!(c>='a' && c<='z') && !(c>='A' && c<='Z') && !(c>='0' && c<='9') && c!='_' && c!='-') break;
				entry.name+=c;
				rest.remove_prefix(1);
			}
			if (entry.name.empty()) throw ParseError{line,"name"};
			expect('=',"=");
			expect('{',"{");
			skip();
			do {
				if (rest.empty()) throw ParseError{line,"}"};
				entry.pairs.push_back(pair());
				skip();
				if (take(',')) skip();
			} while (!take('}'));
			entries.push_back(std::move(entry));
			skip();
			if (take(',')) skip();
		}
		return entries;
	}
};
inline constexpr auto injectionTemplate=R"(# first = {
#   1000 = "AA BB",
#   1002 = "CC DD"
# },
# second = { 1000 = "11 22" }
)";
}
