#pragma once
#include "Transport/Transport.hpp"
#include "Ext/Crypto.hpp"
#include <array>
#include <filesystem>

namespace casioemu::server {
inline std::string finishHash(crypto::SHA256& hash) {
	uint8_t bytes[32];
	hash.final(bytes);
	constexpr char hex[]="0123456789abcdef";
	std::string out;
	out.reserve(64);
	for (auto b:bytes) {
		out+=hex[b>>4];
		out+=hex[b&15];
	}
	return out;
}

inline std::string contentHash(std::string_view bytes) {
	crypto::SHA256 hash;
	hash.update(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size());
	return finishHash(hash);
}

inline std::string fileHash(std::istream& file) {
	crypto::SHA256 hash;
	std::array<char,32768> buffer;
	while (file.read(buffer.data(),buffer.size()) || file.gcount())
		hash.update(reinterpret_cast<const uint8_t*>(buffer.data()),file.gcount());
	if (!file.eof() || file.bad()) return {};
	file.clear();
	file.seekg(0);
	return finishHash(hash);
}

inline std::string panelRevision(const std::filesystem::path& path) {
	std::ifstream file(path,std::ios::binary);
	return fileHash(file);
}

// GET/HEAD If-None-Match uses weak comparison, including lists of validators.
inline void cacheResource(const net::Request& req,net::Response& res,const std::string& revision,bool immutable) {
	res.set_header("Cache-Control",immutable && !revision.empty()
		? "private, max-age=31536000, immutable" : "private, no-cache");
	if (revision.empty()) return;
	const auto tag="\""+revision+"\"";
	res.set_header("ETag",tag);
	const auto value=req.get_header_value("If-None-Match");
	std::string_view rest=value;
	while (!rest.empty()) {
		auto split=rest.find(',');
		auto item=rest.substr(0,split);
		const auto start=item.find_first_not_of(" \t");
		if (start!=item.npos) {
			item=item.substr(start,item.find_last_not_of(" \t")-start+1);
			if (item.starts_with("W/")) item.remove_prefix(2);
			if (item=="*" || item==tag) {
				res.status=304;
				res.file.reset();
				res.body.clear();
				return;
			}
		}
		if (split==rest.npos) break;
		rest.remove_prefix(split+1);
	}
}
}
