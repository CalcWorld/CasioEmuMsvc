#include "Chipset/Chipset.hpp"
#include "Desktop/Frontend.hpp"
#include "Gui/CodeViewer.hpp"
#include "Gui/Ui.hpp"
#include "Gui/imgui/imgui_impl_sdl2.h"
#include "Gui/imgui/imgui_impl_sdlrenderer2.h"
#include "Gui/imgui/imgui_internal.h"
#include "Localization.h"
#include <SDL.h>
#include <algorithm>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string_view>

SDL_Texture* bg_txt = nullptr;

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

struct Drawn {
	size_t vertices = 0;
	std::string text;
	ImVec2 start{}, end{};
	float rowHeight = 0;
};

Drawn drawCode(float x, float y) {
	ImGui_ImplSDLRenderer2_NewFrame();
	ImGui_ImplSDL2_NewFrame();
	ImGui::GetIO().AddMousePosEvent(x,y);
	ImGui::NewFrame();
	ImGui::SetNextWindowPos({12,12},ImGuiCond_Always);
	ImGui::SetNextWindowSize({640,480},ImGuiCond_Always);
	ImGui::Begin("ePS code help test");
	ImGui::LogToBuffer();
	auto* parent=ImGui::GetCurrentWindow();
	code_viewer->RenderCore();
	Drawn out;
	for (const auto* child:ImGui::GetCurrentContext()->Windows) {
		if (child->ParentWindow==parent && std::string_view(child->Name).find("##scrolling")!=std::string_view::npos) {
			out.start={child->WorkRect.Min.x,child->DC.CursorStartPos.y};
			out.end=child->InnerClipRect.Max;
			out.rowHeight=ImGui::GetTextLineHeightWithSpacing();
			break;
		}
	}
	// Ending the parent window automatically finishes and clears the log.
	out.text=ImGui::GetCurrentContext()->LogBuffer.c_str();
	ImGui::LogFinish();
	ImGui::End();
	ImGui::Render();
	auto* data=ImGui::GetDrawData();
	out.vertices=data ? size_t(data->TotalVtxCount) : 0;
	if (data) ImGui_ImplSDLRenderer2_RenderDrawData(data);
	SDL_RenderPresent(renderer);
	return out;
}
} // namespace

int main(int argc, char** argv) try {
	using namespace casioemu;
	require(argc==2,"expected a disposable ePS model path");
	SDL_SetHint(SDL_HINT_RENDER_DRIVER,"software");
	require(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_TIMER|SDL_INIT_EVENTS)==0,SDL_GetError());
	struct Sdl { ~Sdl() { SDL_Quit(); } } sdl;
	g_local.ChangeLanguage("en_US",false);
	const auto expected = g_local.Get("CodeViewer.Help.NOP");
	const auto unknown = g_local.Get("CodeViewer.Help.Unknown");
	require(expected!="CodeViewer.Help.NOP","missing test translation");
	std::map<std::string,std::string> args{{"model",argv[1]},{"paused","1"}};
	Emulator emu(args,true);
	require(emu.chipset.epscpu!=nullptr,"model is not ePS");
	DesktopFrontend frontend(emu);
	m_emu=&emu;
	bool gui=false;
	test_gui(&gui,frontend.window,frontend.renderer);
	require(gui && code_viewer,"desktop code view did not initialize");
	struct Gui {
		Emulator& emu;
		~Gui() { emu.StopScheduler(); gui_cleanup(); m_emu=nullptr; }
	} clean{emu};
	SDL_ShowWindow(window);
	ImGui::GetIO().IniFilename=nullptr;

	std::vector<CodeElem> lines;
	for (unsigned i=0; i<160 && lines.empty(); ++i) {
		drawCode(-100,-100);
		lines=code_viewer->GetDisassembly(0,256);
		if (lines.empty()) SDL_Delay(10);
	}
	const auto nop=std::find_if(lines.begin(),lines.end(),[](const auto& row) {
		return !row.is_label && std::string_view(row.srcbuf).ends_with(" NOP");
	});
	require(nop!=lines.end(),"no known NOP in the first 256 decoded rows");
	code_viewer->JumpTo(nop->offset);
	drawCode(-100,-100);
	const auto geometry=drawCode(-100,-100);
	require(geometry.rowHeight>0 && geometry.vertices>0,"actual ImGui Code scene was not drawn");
	// Try visible row centers (the viewport can also show reset labels).
	// The actual help text is only logged/drawn when DrawContent hovered an instruction.
	bool sawUnknown=false;
	for(float y=geometry.start.y+geometry.rowHeight/2;y<geometry.end.y;y+=geometry.rowHeight) {
		if(y<12) continue;
		// The row is an AllowItemOverlap selectable; it must be the hovered
		// item in two successive frames before IsItemHovered reports it.
		drawCode(geometry.start.x+90,y);
		const auto image=drawCode(geometry.start.x+90,y);
		if (image.text.find(expected)!=std::string::npos) {
			std::cout<<"PASS ePS ImGui hover rendered localized NOP help ("<<image.vertices<<" vertices)\n";
			return 0;
		}
		sawUnknown |= image.text.find(unknown)!=std::string::npos;
	}
	if(sawUnknown) std::cerr<<"Hover rendered unknown-instruction help instead of NOP help\n";
	throw std::runtime_error("known NOP hover did not render its instruction help");
} catch (const std::exception& e) {
	std::cerr<<"ePS Code help: "<<e.what()<<'\n';
	return 1;
}
