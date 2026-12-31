#include "Plugin.hpp"
#include <discord_rpc.h>
#include <ctime>

namespace plugin {
namespace {
struct Presence {
    bool initialized=false, connected=false;
    bool showName=true, showTime=true, showRepository=true;
    std::string details;
    int64_t start=0;
    std::time_t idleSince=std::time(nullptr);
    bool idle=true;

    void update(const Json& activity) {
        std::string text;
        if (activity.empty()) {
            if (!idle) idleSince=std::time(nullptr);
            text="Choosing a model...";
        } else if (activity.size()>1) {
            text="Running "+std::to_string(activity.size())+" calculators";
        } else if (showName) {
            text="Model: "+activity.front().at("name").get<std::string>();
            // Keep a UTF-8 code point intact at the Discord field boundary.
            if (text.size()>128) {
                size_t end=128;
                while ((text[end]&0xc0)==0x80) --end;
                text.resize(end);
            }
        } else text="Using CasioEmu";
        idle=activity.empty();
        const int64_t since=!showTime ? 0 : idle ? idleSince : activity.front().at("startedAt").get<int64_t>();
        if (text==details && since==start) return;
        details=std::move(text);
        start=since;
        DiscordRichPresence rpc{};
        rpc.details=details.c_str();
        rpc.startTimestamp=start;
        if (showRepository) {
            rpc.button1Label="View Repository";
            rpc.button1Url="https://github.com/telecomadm1145/CasioEmuMsvc";
        }
        Discord_UpdatePresence(&rpc);
    }
} presence;
}

Json invoke(Host host,std::string_view method,const Json& args) {
    if (method=="init") {
        host.request("tick",1000);
        presence=Presence{};
        presence.showName=args.at("showModelName");
        presence.showTime=args.at("showElapsedTime");
        presence.showRepository=args.at("showRepository");
        DiscordEventHandlers handlers{};
        handlers.ready=[](const DiscordUser*) { presence.connected=true; };
        handlers.disconnected=[](int,const char*) { presence.connected=false; };
        Discord_Initialize("1494244788055179344",&handlers,0,nullptr);
        presence.initialized=true;
    } else if (method=="tick") {
        presence.update(host.request("activity"));
        Discord_UpdateConnection();
        Discord_RunCallbacks();
    } else if (method=="shutdown" && presence.initialized) {
        Discord_ClearPresence();
        if (presence.connected) Discord_UpdateConnection();
        Discord_Shutdown();
        presence.initialized=false;
    }
    return nullptr;
}
}
