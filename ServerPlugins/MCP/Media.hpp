#pragma once
#include "Plugin.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <miniz.h>

namespace plugin::media {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

inline fs::path file(const std::string& name,const char* extension) {
    static const std::regex valid("[a-zA-Z0-9_-][a-zA-Z0-9_.-]{0,119}");
    if (!std::regex_match(name,valid) || !name.ends_with(extension))
        throw std::invalid_argument(std::string("Expected a simple filename ending in ")+extension);
    fs::path root="mcp";
    fs::create_directories(root);
    auto path=root/name;
    if (fs::is_symlink(path)) throw std::invalid_argument("Unexpected symbolic link");
    return path;
}

inline Json snapshot(Host host, const std::string& instance, const Json& args, bool importing) {
    auto path=file(args.at("path"),".snapshot");
    Json options={{"instanceId",instance},{"import",importing}};
    std::fstream stream;
    CE_Stream io{&stream,
        [](void* ctx,uint8_t* data,size_t size)->int {
            return bool(static_cast<std::fstream*>(ctx)->read(reinterpret_cast<char*>(data),size));
        },
        [](void* ctx,const uint8_t* data,size_t size,uint64_t)->int {
            return bool(static_cast<std::fstream*>(ctx)->write(reinterpret_cast<const char*>(data),size));
        }};
    if (importing) {
        options["size"]=fs::file_size(path);
        stream.open(path,std::ios::binary|std::ios::in);
    } else {
        if (fs::exists(path)) throw std::runtime_error("Choose a new snapshot filename");
        options["id"]=args.value("id",0u);
        options["subtree"]=args.value("subtree",false);
        stream.open(path,std::ios::binary|std::ios::out);
    }
    if (!stream) throw std::runtime_error("Cannot open snapshot file");
    try {
        auto result=host.request("snapshot",options,&io);
        stream.close();
        if (!stream) throw std::runtime_error("Cannot close snapshot file");
        result["path"]=path.generic_string();
        return result;
    } catch (...) {
        if (!importing) {
            stream.close();
            std::error_code ignored;
            fs::remove(path,ignored);
        }
        throw;
    }
}

struct LcdFrame {
    Bytes pixels;
    uint64_t duration;
};

inline std::string base64(const std::string& data) {
    static constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    unsigned bits=0,count=0;
    for (unsigned char c:data) {
        bits=(bits<<8)|c;
        count+=8;
        while (count>=6) {count-=6;out+=alphabet[(bits>>count)&63];}
    }
    if (count) out+=alphabet[(bits<<(6-count))&63];
    while (out.size()%4) out+='=';
    return out;
}

// Encode LCD alpha planes outside the worker and its state lock. APNG uses
// full grayscale frames, with durations derived from actual frame changes.
inline std::string png(const std::vector<LcdFrame>& frames,unsigned w,unsigned h) {
    auto be=[](uint32_t v) {return std::string{char(v>>24),char(v>>16),char(v>>8),char(v)};};
    std::string out="\x89PNG\r\n\x1a\n";
    auto chunk=[&](const char* type,const std::string& payload) {
        out+=be(uint32_t(payload.size()));
        const auto start=out.size();
        out+=type;
        out+=payload;
        out+=be(uint32_t(mz_crc32(0,reinterpret_cast<const unsigned char*>(out.data()+start),out.size()-start)));
    };
    const auto dimensions=be(w)+be(h);
    chunk("IHDR",dimensions+std::string("\x08\0\0\0\0",5));
    if (frames.size()>1) chunk("acTL",be(uint32_t(frames.size()))+be(0));
    unsigned seq=0;

    for (size_t i=0;i<frames.size();++i) {
        if (frames.size()>1) {
            auto ms=std::clamp<uint64_t>(frames[i].duration,1,65535);
            chunk("fcTL",be(seq++)+dimensions+be(0)+be(0)+be(uint32_t(ms)<<16|1000)+std::string(2,0));
        }
        const auto& pixels=frames[i].pixels;
        if (!w || !h || pixels.size()!=size_t(w)*h) throw std::runtime_error("No pixel LCD");
        Bytes raw;
        raw.reserve((w+1)*h);
        for (size_t p=0;p<pixels.size();++p) {
            if (!(p%w)) raw.push_back(0);
            raw.push_back(255-pixels[p]);
        }
        mz_ulong length=mz_compressBound(static_cast<mz_ulong>(raw.size()));
        std::string compressed(length,0);
        if (mz_compress2(reinterpret_cast<unsigned char*>(compressed.data()),&length,raw.data(),
            static_cast<mz_ulong>(raw.size()),3)!=MZ_OK) throw std::runtime_error("LCD compression failed");
        compressed.resize(length);
        if (!i) chunk("IDAT",compressed);
        else chunk("fdAT",be(seq++)+compressed);
    }
    chunk("IEND",{});
    return out;
}

inline Json capture(Host host,const std::string& instance,bool recording) {
    std::vector<LcdFrame> frames;
    CE_Stream io{&frames,nullptr,[](void* ctx,const uint8_t* data,size_t size,uint64_t ms)->int {
        try {
            static_cast<std::vector<LcdFrame>*>(ctx)->push_back({Bytes(data,data+size),ms});
            return 1;
        } catch (...) {return 0;}
    }};
    auto result=host.request("display",{{"instanceId",instance},{"op",recording?"record":"screenshot"},{"start",false}},&io);
    if (frames.empty()) throw std::runtime_error("No LCD frames");
    auto image=png(frames,result.at("width"),result.at("height"));
    result.erase("width");
    result.erase("height");
    if (recording) {
        auto path=file("lcd-"+std::to_string(std::chrono::system_clock::now().time_since_epoch().count())+".png",".png");
        std::ofstream out(path,std::ios::binary);
        out.exceptions(std::ios::badbit|std::ios::failbit);
        out<<image;
        out.close();
        result["path"]=path.generic_string();
    } else result["png"]=base64(image);
    return result;
}
}
