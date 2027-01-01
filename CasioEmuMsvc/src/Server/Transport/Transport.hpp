#pragma once
#include "../../Models/ModelImportLimits.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace casioemu::net {
inline constexpr size_t maxPathBytes=2048, pluginBodyBytes=64*1024;
inline constexpr size_t requestBodyLimit(std::string_view path) {
    return (path=="/api/local/import" || path=="/api/local/import-files") ? library::maxImportBytes : 4*1024*1024;
}

// These values own all their storage; uWS request views expire on callback return.
struct Request {
	std::string method,path,remote_addr,body,id,grant,version;
	std::map<std::string,std::string> headers;
	std::string parameter;
    // Set only by an application adapter after checking the native document.
    // Never extracted from HTTP headers or IPC request arguments.
    bool desktop=false;
	std::string get_header_value(std::string key) const {
		for(auto& c:key) if(c>='A' && c<='Z') c+='a'-'A';
		auto it=headers.find(key);
		return it==headers.end()?std::string{}:it->second;
	}
};
struct Response {
	int status=200;
	bool restart=false;
	std::string_view staticBody; // Only for program-lifetime embedded data.
	std::shared_ptr<std::istream> file;
	size_t fileSize=0;
	std::map<std::string,std::string> headers;
	std::string body;
	void set_header(std::string key,std::string value) { headers[std::move(key)]=std::move(value); }
	void set_content(std::string data,std::string mime) {
		body=std::move(data);
		set_header("Content-Type",std::move(mime));
	}
	void set_redirect(std::string location) { status=302; set_header("Location",std::move(location)); }
};

using Packet=std::shared_ptr<const std::string>;
using Wake=std::function<void()>;
// All callbacks except wake run on the loop. A null packet means "nothing
// pending", an empty packet closes the connection.
struct Session {
	std::function<bool(std::string_view)> message;
	std::function<Packet()> next;
	std::function<void()> disconnect;
};
struct Service {
	std::function<Response(Request&)> http;
	std::function<Session(const Request&,Wake)> connect;
	std::function<void()> onListen;
	std::string host="127.0.0.1";
	unsigned port=8796, maxPayload=0;
	size_t httpBodyLimit=0; // Zero preserves the main service limits.
	bool run(const std::atomic<bool>& stopping);
};
}
