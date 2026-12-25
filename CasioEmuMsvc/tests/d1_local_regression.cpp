#include "API/DebugHardware.hpp"
#include "API/DebugMemory.hpp"
#include "API/DebugSnapshots.hpp"
#include "API/ExecutionTools.hpp"
#include "Core/Directory5800.hpp"
#include "Gui/CodeViewer.hpp"
#include "Desktop/Frontend.hpp"
#include "Gui/Ui.hpp"
#include "Gui/SnapshotWindow.h"
#include "Gui/imgui/imgui_impl_sdlrenderer2.h"
#include "Localization.h"
#define _NO_FUND_API
#include "Plugin/PluginApi.h"
#undef _NO_FUND_API
#include <SDL.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <map>
#include <stdexcept>
#include <cstring>
#include <sstream>

extern PluginApi* g_pluginapi;
SDL_Texture* bg_txt=nullptr; // desktop-only background resource normally supplied by main

namespace {
void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
void snapshotGuiTransaction(casioemu::Emulator& emu) {
	using namespace casioemu;
	const auto path=emu.GetModelFilePath("snapshots.snapshot");
	auto read=[&]{
		std::ifstream file(path,std::ios::binary);
		require(bool(file),"open snapshot disk state");
		return std::string(std::istreambuf_iterator<char>(file),{});
	};
	auto write=[&](const std::string& data) {
		std::ofstream file;
		file.exceptions(std::ios::failbit|std::ios::badbit);
		file.open(path,std::ios::binary|std::ios::trunc);
		file.write(data.data(),data.size());
		file.close();
	};
	const auto disk=read();
	const auto before=DebugSnapshotTree(emu);
	require(!before.empty(),"initial committed desktop snapshot tree");

	SnapshotWindow snapshots;
	auto& io=ImGui::GetIO();
	ImVec2 saveCenter{};
	bool errorVisible=false;
	int vertices=0;
	auto frame=[&](bool dismiss=false) {
		io.DisplaySize=ImVec2(1280,800);
		io.DeltaTime=1.0f/60;
		ImGui::NewFrame();
		ImGui::SetNextWindowPos(ImVec2(38,36),ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(1000,700),ImGuiCond_Always);
		ImGui::Begin("P0 Snapshot Test",nullptr,ImGuiWindowFlags_NoSavedSettings);
		const auto top=ImGui::GetCursorScreenPos();
		const auto size=ImGui::CalcTextSize("SnapshotWindow.Save"_lc);
		const auto pad=ImGui::GetStyle().FramePadding;
		saveCenter=ImVec2(top.x+pad.x+size.x/2,top.y+pad.y+size.y/2);
		snapshots.RenderCore();
		errorVisible=ImGui::IsPopupOpen("SnapshotWindow.ErrorTitle"_lc);
		if(dismiss && ImGui::BeginPopupModal("SnapshotWindow.ErrorTitle"_lc)) {
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		ImGui::End();
		ImGui::Render();
		auto* draw=ImGui::GetDrawData();
		if(draw && draw->Valid) {
			vertices=draw->TotalVtxCount;
			ImGui_ImplSDLRenderer2_RenderDrawData(draw);
			SDL_RenderPresent(::renderer);
		}
	};
	auto saveClick=[&] {
		io.AddMousePosEvent(saveCenter.x,saveCenter.y);
		frame();
		io.AddMouseButtonEvent(0,true);
		frame();
		io.AddMouseButtonEvent(0,false);
		frame();
	};
	frame();
	frame();
	require(vertices>0,"actual ImGui Snapshot toolbar draw");
	const std::string damaged="corrupt snapshot test data";
	write(damaged);
	saveClick();
	require(errorVisible,"ImGui Snapshot Save opened the actual error modal");
	auto failed=DebugSnapshotTree(emu);
	require(failed.size()==before.size() && failed.back().Id==before.back().Id && read()==damaged,
	        "failed ImGui Save left tree and existing damaged disk untouched");
	write(disk);
	frame(true);
	frame();
	saveClick();
	auto saved=DebugSnapshotTree(emu);
	require(!errorVisible && saved.size()==before.size()+1 && saved.back().Id==before.back().Id+1,
	        "successful ImGui Save retry appended exactly the expected ID");
	require(read()!=disk && vertices>0,"successful ImGui retry produced file and rendered row");
	std::cout<<"PASS actual ImGui Snapshot Save error modal and same next ID on retry: "<<vertices<<" vertices\n";
}

void signalTest() {
	casioemu::DebugSignal<int> a,b;
	std::vector<int> seen;
	casioemu::DebugConnection later;
	auto first=a.Subscribe([&](int x){seen.push_back(x); later.Reset();});
	later=a.Subscribe([&](int x){seen.push_back(x+10);});
	auto second=b.Subscribe([&](int x){seen.push_back(x+20);});
	a.Emit(1); b.Emit(2); first.Reset(); a.Emit(3);
	require(seen==std::vector<int>({1,22}),"debug event ownership/order/retirement");
    casioemu::DebugSignal<int> ordered;
    auto dormant=ordered.Subscribe([&](int x){seen.push_back(x+30);},false);
    require(!ordered.HasSubscribers(),"idle hot-path connection is dormant");
    ordered.Emit(3);
    auto plugin=ordered.Subscribe([&](int x){seen.push_back(x+40);});
    ordered.Emit(4);
    dormant.SetEnabled(true);
    ordered.Emit(5);
    dormant.SetEnabled(false);
    ordered.Emit(6);
    require(seen==std::vector<int>({1,22,44,35,45,46}),"dormant hook preserves original plugin order");
    plugin.Reset();
    require(!ordered.HasSubscribers(),"disabled hook does not dispatch");
    dormant.Reset();
    require(!ordered.HasSubscribers(),"removing disabled hook does not underflow count");
	std::cout<<"PASS event lifetime and independent channels\n";
}
void directoryTest() {
	std::array<uint8_t,0x8000> pram{};
	auto byte=[&](uint32_t a){return pram.at(a-0x40000);};
	auto word=[&](uint32_t a,uint32_t value){
		for (unsigned i=0;i<4;++i) pram.at(a-0x40000+i)=uint8_t(value>>(8*i));
	};
	pram[0x60]='D'; word(0x40060+12,0x40200); word(0x40060+16,6);
	for (unsigned i=0;i<6;++i) {
		pram[0x200+i*24]='A'+i;
		word(0x40200+i*24+12,0x100+i);
		word(0x40200+i*24+16,i+1);
	}
	auto root=casioemu::ReadFx5800Directory(0,0,byte);
	require(root && root->entries.size()==1 && root->entries[0].valid,"5800P root directory");
	auto sub=casioemu::ReadFx5800Directory(root->entries[0].address,root->entries[0].count,byte);
	require(sub && sub->entries.size()==6 && sub->entries.back().name=="F","5800P sixth entry");
	require(!casioemu::ReadFx5800Directory(0x47fff,1,byte),"5800P malformed directory");
	std::cout<<"PASS 5800P directory sixth entry and invalid span\n";
}
}

int main(int argc,char** argv) try {
	using namespace casioemu;
	std::cout.setf(std::ios::unitbuf);
	require(argc==2,"expected synthetic model path");
	signalTest();
    for(unsigned hz:{262144u,4194304u,268435456u}) {
        Emulator::Cycles nominal{},elapsed{};
        nominal.Setup(hz,20);elapsed.Setup(hz,20);
        uint64_t a=0,b=0;
        for(int i=0;i<50;++i)a+=nominal.GetDelta();
        for(int i=0;i<1000;++i)b+=elapsed.GetDelta(1);
        require(a==hz&&b==hz,"elapsed accounting preserves fractional cycle totals");
    }
    std::cout<<"PASS exact nominal/elapsed cycle accounting at three rates\n";
	directoryTest();
	SDL_SetHint(SDL_HINT_RENDER_DRIVER,"software");
	require(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_TIMER|SDL_INIT_EVENTS|SDL_INIT_AUDIO)==0,SDL_GetError());
	g_local.Load();
	ThemeManager::Instance().LoadSettings();
	std::map<std::string,std::string> args{{"model",argv[1]},{"paused","1"}};
	{
		Emulator emu(args,true);
		DesktopFrontend frontend(emu);
		struct StopOnExit { Emulator& emu; ~StopOnExit() { emu.Shutdown(); } } stop{emu};
		m_emu=&emu;
		auto& tools=DebuggerFor(emu);
        require(!emu.debugEvents.instruction.HasSubscribers()&&!emu.debugEvents.read.HasSubscribers()&&
                !emu.debugEvents.write.HasSubscribers(),"idle debugger has no per-cycle subscriptions");
		emu.SetPaused(true);
		const uint32_t start=0x0100, ram=GetRamBaseAddr(emu.hardware_id)+32;
		CpuDebugger cpu(emu);
		require(cpu.write("PC",start),"set first synthetic NOP");
		require(EditDebugByte(emu,ram,0x35),"seed RAM");
		require(tools.Configure(MemoryBreakpoint{ram,false,true,false}),"memory candidate");
        require(emu.debugEvents.instruction.HasSubscribers()&&emu.debugEvents.read.HasSubscribers()&&
                !emu.debugEvents.write.HasSubscribers(),"read point arms only needed hooks");

		emu.chipset.cpu.reg_dsr.raw=2;
		require(PeekDebugByte(emu,ram)==0x35,"inspect ignored absolute DSR");
		require(tools.NxHits(ram,false).empty(),"inspect skipped CPU watchpoint");
		emu.chipset.cpu.reg_dsr.raw=0;
		(void)emu.chipset.mmu.ReadData(ram);
#ifdef DBG
		require(tools.NxHits(ram,false).size()==1,"guest bus generated watchpoint");
#endif
		require(EditDebugByte(emu,0xf291,1) && EditDebugByte(emu,0xf292,1),"enter synthetic UART receive mode");
		std::istringstream serial("Q");
		struct RestoreInput {
			std::streambuf* previous;
			~RestoreInput() { std::cin.rdbuf(previous); }
		};
		{
			RestoreInput restore{std::cin.rdbuf(serial.rdbuf())};
			for (unsigned i=0;i<8 && PeekDebugByte(emu,0xf290)==0;++i) tools.Run(DebugRun::StepInto);
		}
		require(PeekDebugByte(emu,0xf290)=='Q' && PeekDebugByte(emu,0xf290)=='Q',"inspection did not consume real UART FIFO");
		require(emu.chipset.mmu.ReadData(0xf290)=='Q' && PeekDebugByte(emu,0xf290)==0,"guest read consumed UART FIFO");
		require(cpu.write("PC",start),"rewind synthetic visual fixture PC");
		std::cout<<"PASS real UART FIFO peek versus guest bus access\n";
        require(tools.RemoveMemory(ram,false)&&!emu.debugEvents.instruction.HasSubscribers()&&
                !emu.debugEvents.read.HasSubscribers(),"removed point retires hot hooks");
        require(tools.Watch(ram,DebugWatchAction::Track)&&!emu.debugEvents.read.HasSubscribers(),
                "ordinary tracked address has no MMU intercept");
        require(tools.Watch(ram,DebugWatchAction::Freeze,0x47)&&emu.debugEvents.read.HasSubscribers()&&
                emu.debugEvents.write.HasSubscribers(),"freeze arms both MMU intercepts");
#ifdef DBG
        require(emu.chipset.mmu.ReadData(ram)==0x47,"frozen read uses actual intercept");
        emu.chipset.mmu.WriteData(ram,0x89);
        require(emu.chipset.mmu.ReadData(ram)==0x47,"frozen write cannot change value");
#endif
        require(tools.Watch(ram,DebugWatchAction::Delete)&&!emu.debugEvents.read.HasSubscribers()&&
                !emu.debugEvents.write.HasSubscribers(),"unfreeze retires MMU intercepts");
        std::cout<<"PASS idle debugger, ordered dormant hook, live point and freeze/unfreeze\n";

		require(IsDebugIrqVector(5)&&IsDebugIrqVector(63)&&!IsDebugIrqVector(4)&&!IsDebugIrqVector(64),"debug IRQ range");
		SetDebugClockHz(emu,1000000);
		require(ReadDebugHardware(emu).cycles_per_second==1000000,"literal Hz");
		require(!SetDebugHardware(emu,HardwareDebugControl::Brightness,9),"reject bad brightness");
		require(SetDebugHardware(emu,HardwareDebugControl::Pd,13) && ReadDebugHardware(emu).pd==13,"PD typed op");
		bool gui=false;
		test_gui(&gui,frontend.window,frontend.renderer);
		require(gui && ImGui::GetCurrentContext() && code_viewer,"legacy ImGui did not initialize");
		SDL_ShowWindow(window);
		for(auto* w:windows) w->open=(w==code_viewer);
		code_viewer->BringToFront();

		size_t vertices=0;
		for(unsigned i=0;i<200;++i) {
			gui_loop();
			if (auto* dd=ImGui::GetDrawData();dd && dd->Valid) vertices=dd->TotalVtxCount;
			if (!code_viewer->GetDisassembly(start,2).empty()) break;
			SDL_Delay(10);
		}
		require(vertices>0 && !code_viewer->GetDisassembly(start,2).empty(),"actual disassembly draw data");
		const auto before=tools.Pc();
		code_viewer->BringToFront();
		gui_loop();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F11,true);
		gui_loop();
		ImGui::GetIO().AddKeyEvent(ImGuiKey_F11,false);
		gui_loop();
		std::cout<<"ImGui F11 observed PC "<<std::hex<<before<<" -> "<<tools.Pc()<<std::dec<<"\n";
		require(tools.Pc()==before+2,"ImGui F11 did not step the shared debugger at the synthetic NOP");
		std::cout<<"PASS actual ImGui draw and Code F11: "<<vertices<<" vertices, PC "<<std::hex<<before<<" -> "<<tools.Pc()<<std::dec<<"\n";

		auto* v2=static_cast<IDebugger*>(g_pluginapi->QueryInterface(typeid(IDebugger).name()));
		require(g_pluginapi->GetVersion()==2 && v2,"desktop plugin debugger v2 facade");
		v2->WriteCode(start,{0xaf,0xfe}); // change to the other benign synthetic NOP encoding
		bool edited=false;
		for(unsigned i=0;i<120 && !edited;++i) {
			gui_loop();
			const auto lines=code_viewer->GetDisassembly(start,1);
			edited=!lines.empty() && std::string_view(lines.front().srcbuf).starts_with("FEAF");
			if(!edited) SDL_Delay(10);
		}
		require(edited,"legacy v2 code edit invalidated the actual ImGui disassembly");
		std::cout<<"PASS plugin v2 code edit and live ImGui disassembly refresh\n";

		require(tools.Configure(ExecutionBreakpoint{0x104,true}),"install address breakpoint");
        require(emu.debugEvents.instruction.HasSubscribers(),"execution point arms instruction hook");
		emu.chipset.Reset();
		require(tools.ExecutionPoints().size()==1 && tools.ExecutionPoints().front().address==0x104,"breakpoint after reset");
		require(tools.Run(DebugRun::StepInto) && tools.Pc()==0x102,"execute the pending reset vector first");
		require(tools.Run(DebugRun::StepInto) && tools.Reason()=="execution" && tools.Pc()==0x104,"revisit hits same address");
		std::string error;
		require(DebugReloadRom(emu,error),"synthetic ROM reload");
		require(tools.ExecutionPoints().size()==1 && tools.ExecutionPoints().front().address==0x104,"breakpoint after reload");

		const auto root=SaveDebugSnapshot(emu,0,"root",false);
		require(EditDebugByte(emu,ram,0x42),"edit after snapshot");
		const auto child=SaveDebugSnapshot(emu,root,"child",false,{'L','C','D',1,0});
		const auto tree=DebugSnapshotTree(emu);
		require(tree.size()==2 && tree[1].ParentId==root && tree[1].Id==child,"shared snapshot tree");
		require(DebugSnapshotPreview(emu,child)==std::vector<uint8_t>({'L','C','D',1,0}),"preserve neutral preview byte payload");
		RestoreDebugSnapshot(emu,child);
		require(PeekDebugByte(emu,ram)==0x42,"snapshot restore RAM");
		auto exported=std::filesystem::path(argv[1])/"subtree.snapshot";
		ExportDebugSnapshots(emu,exported,root,true);
		ImportDebugSnapshots(emu,exported);
		auto imported=DebugSnapshotTree(emu);
		require(imported.size()==4 && imported[3].ParentId==imported[2].Id && imported[2].Id!=root,"snapshot import remaps subtree");
		require(DeleteDebugSnapshot(emu,root) && DebugSnapshotTree(emu).size()==2,"snapshot delete subtree");
		std::cout<<"PASS address bp across reset/reload, debugger memory, hardware and snapshot operations\n";

		snapshotGuiTransaction(emu);

		emu.Shutdown();
		emu.StopScheduler();
		gui_cleanup();
		m_emu=nullptr;
	}
	SDL_Quit();
	return 0;
} catch (const std::exception& e) { std::cerr<<"D1 regression: "<<e.what()<<'\n'; return 1; }
