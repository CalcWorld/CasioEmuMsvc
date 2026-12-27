#pragma once
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

namespace casioemu::base64 {
inline constexpr std::string_view alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

inline std::string toBase64(std::string_view bytes) {
    std::string out;
    out.reserve((bytes.size()+2)/3*4);
    for (size_t at=0;at<bytes.size();at+=3) {
        const unsigned a=static_cast<unsigned char>(bytes[at]);
        const unsigned b=at+1<bytes.size()?static_cast<unsigned char>(bytes[at+1]):0;
        const unsigned c=at+2<bytes.size()?static_cast<unsigned char>(bytes[at+2]):0;
        out+=alphabet[a>>2];
        out+=alphabet[((a&3)<<4)|(b>>4)];
        out+=at+1<bytes.size()?alphabet[((b&15)<<2)|(c>>6)]:'=';
        out+=at+2<bytes.size()?alphabet[c&63]:'=';
    }
    return out;
}

inline std::string fromBase64(std::string_view text,size_t max) {
    if (text.size()%4 || text.size()>(max+2)/3*4) throw std::invalid_argument("Invalid payload");
    std::string out;
    out.reserve(text.size()/4*3);
    static constexpr auto lookup=[] {
        std::array<unsigned char,256> table{};
        table.fill(255);
        for (unsigned char i=0;i<alphabet.size();++i) table[alphabet[i]]=i;
        return table;
    }();
    auto get=[](char c) {
        auto n=lookup[static_cast<unsigned char>(c)];
        if (n==255) throw std::invalid_argument("Invalid payload");
        return static_cast<unsigned>(n);
    };
    for (size_t i=0;i<text.size();i+=4) {
        const auto a=get(text[i]), b=get(text[i+1]);
        out+=char((a<<2)|(b>>4));
        if (text[i+2]=='=') {
            if (text[i+3]!='=' || i+4!=text.size() || (b&15)) throw std::invalid_argument("Invalid payload");
            break;
        }
        const auto c=get(text[i+2]);
        out+=char((b<<4)|(c>>2));
        if (text[i+3]=='=') {
            if (i+4!=text.size() || (c&3)) throw std::invalid_argument("Invalid payload");
            break;
        }
        out+=char((c<<6)|get(text[i+3]));
    }
    if (out.size()>max) throw std::invalid_argument("Payload too large");
    return out;
}
}
