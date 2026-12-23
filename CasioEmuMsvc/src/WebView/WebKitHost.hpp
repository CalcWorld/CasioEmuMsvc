#pragma once
#include <string_view>

namespace casioemu::desktop::webkit {
inline constexpr std::string_view origin="casioemu://app";
inline constexpr const char* world="CasioEmu";
inline constexpr const char* relay=R"JS(
document.addEventListener('casio-native-request',event=>{
    const message=event.detail;
    if (typeof message!=='string') return;
    if ((location.protocol==='casioemu:' && location.hostname==='app') ||
        (location.href==='about:blank' && message==='emu-activate'))
        window.webkit.messageHandlers.casio.postMessage(message);
});
// Keep the native handler inside the isolated top-frame world. Only the
// current document's outstanding packet can be read.
document.addEventListener('casio-native-read',async event=>{
    if (location.protocol!=='casioemu:' || location.hostname!=='app') return;
    const id=Number(event.detail);
    if (!Number.isSafeInteger(id)) return;
    let bytes;
    try {
        const handler=window.webkit.messageHandlers.casioPacket;
        if (handler) bytes=await handler.postMessage(id);
        else {
            // WKWebView exposes the pending buffer through its local scheme.
            const response=await fetch('casioemu://app/_packet/'+id,{cache:'no-store'});
            if (response.ok) bytes=await response.arrayBuffer();
        }
    } catch {}
    const data=bytes instanceof ArrayBuffer ? bytes : null;
    window.postMessage({type:'casio-native-packet',id,data},'*',data?[data]:[]);
});
)JS";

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
