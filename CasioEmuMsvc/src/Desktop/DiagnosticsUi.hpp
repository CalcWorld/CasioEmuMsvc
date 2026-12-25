#pragma once
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
#include "Platform/Diagnostics.hpp"
#include "Ext/SysDialog.h"
#include "Gui/Localization.h"
#include "Gui/imgui/imgui.h"
#include <SDL.h>

namespace casioemu::desktop {
inline void DiagnosticButtons() {
    if(ImGui::Button("Web.OpenLogDirectory"_lc)) {
        if(!logger::OpenLogDirectory())
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"CasioEmu","Web.LogOpenFailed"_lc,nullptr);
    }
    if(ImGui::Button("Web.ExportDiagnostics"_lc)) {
        SystemDialogs::SaveFileDialog("CasioEmu-diagnostics.txt",[](std::filesystem::path path) {
            if(path.empty())return;
            try {
                auto snapshot=logger::ExportLogs();
                std::ofstream out(path,std::ios::binary|std::ios::trunc);
                out.exceptions(std::ios::badbit|std::ios::failbit);
                out<<snapshot.file->rdbuf();
                out.close();
            } catch(...) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"CasioEmu","Web.LogExportFailed"_lc,nullptr);
            }
        });
    }
}
}
#endif
