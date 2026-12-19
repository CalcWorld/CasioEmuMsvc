#pragma once
#include "ResourceCache.hpp"
#include "tinyxml2/tinyxml2.h"
#include <filesystem>
#include <fstream>

namespace casioemu::server {
namespace fs = std::filesystem;
struct PanelFile {
	std::shared_ptr<std::ifstream> file;
	size_t size=0;
	std::array<char,512> head{};
	std::string_view tag() const { return {head.data(),std::min(size,head.size())}; }
	explicit PanelFile(const fs::path& path) {
		std::error_code ec;
		if (!fs::is_regular_file(path,ec)) return;
		file=std::make_shared<std::ifstream>(path,std::ios::binary|std::ios::ate);
		const auto end=file->tellg();
		if (end<=0 || static_cast<std::uintmax_t>(end)>(std::numeric_limits<size_t>::max)()) return;
		file->seekg(0);
		size=static_cast<size_t>(end);
		if (!file->read(head.data(),tag().size())) size=0;
	}
	uint32_t littleEndian32(size_t position) const {
		uint32_t value=0;
		for (size_t i=0;i<4;++i) value=(value<<8)|uint8_t(head[position+3-i]);
		return value;
	}
	const char* rasterMime() const {
		const auto h=tag();
		if (h.starts_with("\x89PNG\r\n\x1A\n")) return "image/png";
		if (h.starts_with("\xFF\xD8\xFF")) return "image/jpeg";
		if (h.starts_with("GIF87a") || h.starts_with("GIF89a")) return "image/gif";
		if (h.size()>=18 && h.starts_with("BM")) {
			const auto offset=littleEndian32(10), dibSize=littleEndian32(14);
			if (dibSize>=12 && offset>=14 && dibSize<=offset-14 && offset<size) return "image/bmp";
		}
		if (h.starts_with("RIFF") && h.size()>=12 && h.substr(8,4)=="WEBP") return "image/webp";
		if (h.size()>=16 && h.substr(4,4)=="ftyp" && (h.substr(8,4)=="avif" || h.substr(8,4)=="avis")) return "image/avif";
		if (h.size()>=22 && h.starts_with(std::string_view("\0\0\x01\0",4))) return "image/x-icon";
		return nullptr;
	}
	bool maybeXml() const {
		auto prefix=tag();
		if (prefix.starts_with("\xEF\xBB\xBF")) prefix.remove_prefix(3);
		const auto start=prefix.find_first_not_of(" \r\n\t");
		return start==std::string_view::npos || prefix[start]=='<';
	}
	std::string svg() const {
		if (!size || !maybeXml()) return {};
		std::string contents(size,'\0');
		file->seekg(0);
		if (!file->read(contents.data(),size)) return {};
		tinyxml2::XMLDocument xml;
		if (xml.Parse(contents.data(),contents.size())!=tinyxml2::XML_SUCCESS) return {};
		const auto* root=xml.RootElement();
		if (!root || (std::string_view(root->Name())!="svg" && !std::string_view(root->Name()).ends_with(":svg"))
			|| root->NextSiblingElement()) return {};
		return contents;
	}
};

inline void panelHeaders(net::Response& res) {
	res.set_header("Content-Security-Policy","sandbox; default-src 'none'; style-src 'unsafe-inline'; img-src data:");
	res.set_header("X-Content-Type-Options","nosniff");
}

inline void servePanel(const net::Request& req, net::Response& res,const std::string& data,
                       const std::string& mime,const std::string& revision) {
	if (data.empty()) {res.status=404;return;}
	panelHeaders(res);
	cacheResource(req,res,revision,req.version==revision);
	if (res.status!=304) res.set_content(data,mime);
}

inline void localPanel(const fs::path& path, const net::Request& req, net::Response& res) {
	// Only saved model references reach this function; never serve generic files.
	res.status=404;
	PanelFile panel(path);
	if (!panel.size) return;
	if (const char* mime=panel.rasterMime()) {
		panel.file->seekg(0);
		res.file=std::move(panel.file);
		res.fileSize=panel.size;
		res.set_header("Content-Type",mime);
	}
	else {
		auto svg=panel.svg();
		if (svg.empty()) return;
		res.set_content(std::move(svg),"image/svg+xml");
	}
	res.status=200;
	panelHeaders(res);
	const auto revision=res.file?fileHash(*res.file):contentHash(res.body);
	cacheResource(req,res,revision,req.version==revision);
}
}
