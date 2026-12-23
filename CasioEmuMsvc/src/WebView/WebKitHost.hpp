#pragma once
#include "Bridge.hpp"
#include <charconv>
#include <string_view>

namespace casioemu::desktop::webkit {
inline constexpr std::string_view origin="casioemu://app";
inline constexpr const char* world="CasioEmu";
inline constexpr std::string_view packetPrefix="/_packet/";
inline constexpr const char* relay=R"JS(
document.addEventListener('casio-native-request',async event=>{
    const message=event.detail;
    if (typeof message!=='string') return;
    if ((location.protocol==='casioemu:' && location.hostname==='app') ||
        (location.href==='about:blank' && message==='emu-activate'))
        window.webkit.messageHandlers.casio.postMessage(globalThis.casioNativeRoute ?
            await globalThis.casioNativeRoute(message) : message);
});
// Keep the native handler inside the isolated top-frame world. Only the
// current document's outstanding packet can be read.
document.addEventListener('casio-native-read',async event=>{
    if (location.protocol!=='casioemu:' || location.hostname!=='app') return;
    const id=Number(event.detail);
    if (!Number.isSafeInteger(id) || id<=0 || id>0xffffffff) return;
    let bytes;
    try {
        // WebKitGTK's script-message reply serializes ArrayBuffer as an object.
        // Both hosts serve real bytes through the in-process URI scheme instead.
        const binding=await globalThis.casioNativeBinding;
        const response=await fetch('casioemu://app/_packet/'+id+(binding?'?view='+binding:''),{cache:'no-store'});
        if (response.ok) bytes=await response.arrayBuffer();
    } catch {}
    const data=bytes instanceof ArrayBuffer ? bytes : null;
    window.postMessage({type:'casio-native-packet',id,data},'*',data?[data]:[]);
});
)JS";

inline net::Response packetResponse(const Bridge* bridge,std::string_view channel) {
    net::Response result;
    result.set_header("Cache-Control","no-store");
    unsigned id=0;
    if (bridge && !channel.empty()) {
        const auto* end=channel.data()+channel.size();
        auto parsed=std::from_chars(channel.data(),end,id);
        if (parsed.ec==std::errc{} && parsed.ptr==end && id)
            if (auto packet=bridge->binaryPacket(id)) {
                result.set_content(*packet,"application/octet-stream");
                return result;
            }
    }
    result.status=404;
    return result;
}

inline bool local(std::string_view uri) {
    return uri.size()>origin.size() && uri.starts_with(origin) && uri[origin.size()]=='/';
}
inline bool application(std::string_view uri) {
    if (!local(uri)) return false;
    auto path=uri.substr(origin.size());
    path=path.substr(0,path.find_first_of("?#"));
    return path=="/" || path=="/index.html" || path=="/emu" || path=="/emu/" ||
        path=="/debugger" || path=="/debugger/";
}

}
