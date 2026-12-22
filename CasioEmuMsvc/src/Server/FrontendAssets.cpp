#include "FrontendAssets.hpp"
#include "ResourceCache.hpp"
#include <charconv>
#include <span>
#include <zlib.h>

namespace casioemu::server {
namespace {
struct FrontendAsset {
	std::string_view path;
	std::span<const unsigned char> gzip;
	size_t size;
	const char *identityHash, *gzipHash;
};
#include "FrontendData.inc"

enum class Encoding { Identity, Gzip, Unacceptable };

Encoding negotiate(std::string header) {
	for (char& c:header) if (c>='A' && c<='Z') c+='a'-'A';
	double gzip=-1, other=-1, identity=-1;
	std::string_view rest=header;
	auto trim=[](std::string_view value) {
		while (!value.empty() && (value.front()==' ' || value.front()=='\t')) value.remove_prefix(1);
		while (!value.empty() && (value.back()==' ' || value.back()=='\t')) value.remove_suffix(1);
		return value;
	};
	while (!rest.empty()) {
		auto comma=rest.find(',');
		auto item=rest.substr(0,comma);
		auto separator=item.find(';');
		auto name=trim(item.substr(0,separator));
		double q=1;
		if (separator!=item.npos) {
			auto param=trim(item.substr(separator+1));
			q=0;
			if (param.starts_with("q=")) {
				param.remove_prefix(2);
				auto end=param.data()+param.size();
				auto result=std::from_chars(param.data(),end,q,std::chars_format::fixed);
				if (result.ec!=std::errc{} || result.ptr!=end || !(q>=0 && q<=1)) q=0;
			}
		}
		if (name=="gzip" || name=="x-gzip") gzip=q;
		else if (name=="identity") identity=q;
		else if (name=="*") other=q;
		if (comma==rest.npos) break;
		rest.remove_prefix(comma+1);
	}
	if (gzip<0) gzip=other;
	if (gzip>0 && gzip>=identity) return Encoding::Gzip;
	if (identity==0 || (identity<0 && other==0)) return Encoding::Unacceptable;
	return Encoding::Identity;
}

std::string decompress(const FrontendAsset& asset) {
	std::string data(asset.size,'\0');
	z_stream stream{};
	stream.next_in=const_cast<Bytef*>(asset.gzip.data());
	stream.avail_in=static_cast<uInt>(asset.gzip.size());
	stream.next_out=reinterpret_cast<Bytef*>(data.data());
	stream.avail_out=static_cast<uInt>(data.size());
	if (inflateInit2(&stream,MAX_WBITS+16)!=Z_OK) throw std::runtime_error("Cannot initialize gzip");
	auto status=inflate(&stream,Z_FINISH);
	inflateEnd(&stream);
	if (status!=Z_STREAM_END || stream.total_out!=data.size()) throw std::runtime_error("Invalid embedded frontend");
	return data;
}
}

void serveEmbedded(const net::Request& req,net::Response& res,std::string_view path,bool immutable) {
	for (const auto& asset:assets) {
		if (asset.path!=path) continue;
		res.set_header("Vary","Accept-Encoding");
		const auto encoding=negotiate(req.get_header_value("Accept-Encoding"));
		if (encoding==Encoding::Unacceptable) {res.status=406;return;}
		const bool gzip=encoding==Encoding::Gzip;
		res.status=200;
		cacheResource(req,res,gzip?asset.gzipHash:asset.identityHash,immutable);
		if (res.status==304) return;
		if (gzip) {
			res.set_header("Content-Encoding","gzip");
			res.staticBody={reinterpret_cast<const char*>(asset.gzip.data()),asset.gzip.size()};
		} else if (req.method=="HEAD") {
			res.fileSize=asset.size;
		} else if (asset.size) {
			res.body=decompress(asset);
		}
		return;
	}
}
}
