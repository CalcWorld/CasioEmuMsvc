#pragma once
#include <cstdio>
#include "Platform/Log.hpp"
#include <map>
#include <string>

namespace casioemu::server {
	inline constexpr unsigned defaultPort = 8796;
}
int RunWindowsWebView(std::map<std::string,std::string> args, const char* executable);
int RunMacWebView(std::map<std::string,std::string> args, const char* executable);
int RunLinuxWebView(std::map<std::string,std::string> args, const char* executable);
int RunWebServer(const std::map<std::string, std::string>& args, const char* executable);

namespace casioemu {
	inline std::map<std::string, std::string> ParseNativeArguments(int argc, char** argv) {
		std::map<std::string, std::string> args;
		for (int i = 1; i < argc; ++i) {
			std::string value(argv[i]);
			const auto split = value.find('=');
			auto key = split == std::string::npos ? std::string("model") : value.substr(0, split);
			if (split != std::string::npos) value.erase(0, split + 1);
			if (!args.emplace(key, std::move(value)).second) {
				if (key.find_first_of("/\\:")==std::string::npos)
					logger::Warn("Arguments","Duplicate argument #%d: key '%s' already set",i,key.c_str());
				else logger::Warn("Arguments","Duplicate argument #%d ignored",i);
			}
		}
		return args;
}
}
