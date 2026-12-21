#pragma once

#include <charconv>
#include <string>
#include <string_view>

namespace casioemu {

enum class DisassemblyArchitecture { Nx, Eps, T4x };

// The decoder text remains the raw API result. Only replace a known static
// target operand in the listing. A dollar sign elsewhere isn't a placeholder.
inline std::string PresentInstruction(DisassemblyArchitecture architecture, std::string_view text,
		int target, std::string_view symbol) {
	constexpr auto whitespace=" \t\r\n";
	if (target < 0) return std::string(text);
	if (architecture==DisassemblyArchitecture::Nx) {
		if (text.size()<=9 || text[8]!='$') return std::string(text);
		unsigned value=0;
		const auto [next,error]=std::from_chars(text.data()+9,text.data()+text.size(),value,16);
		if (error!=std::errc{} || value!=static_cast<unsigned>(target) ||
				(next!=text.data()+text.size() && std::string_view(" \t;").find(*next)==std::string_view::npos))
			return std::string(text);
		std::string result(text.substr(0,8));
		result.append(symbol.empty()?text.substr(9,size_t(next-text.data())-9):symbol);
		return result.append(text.substr(size_t(next-text.data())));
	}
	if (architecture!=DisassemblyArchitecture::Eps || symbol.empty()) return std::string(text);
	// ePS's static destination is the final hexadecimal operand, sometimes
	// with source operands before it and only the low bits shown by the decoder.
	const auto end=text.substr(0,text.find(';')).find_last_not_of(whitespace);
	if (end==std::string_view::npos) return std::string(text);
	const auto split=text.substr(0,end+1).find_last_of(" \t,");
	if (split==std::string_view::npos) return std::string(text);
	const auto operand=text.substr(split+1,end-split);
	if (!operand.starts_with("0x") || operand.size()<=2 || operand.substr(2).find_first_not_of("0123456789abcdefABCDEF")!=std::string_view::npos)
		return std::string(text);
	std::string result(text.substr(0,split+1));
	result.append(symbol);
	return result.append(text.substr(end+1));
}

} // namespace casioemu
