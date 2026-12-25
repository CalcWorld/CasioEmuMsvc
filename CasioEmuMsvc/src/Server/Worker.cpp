#define NOMINMAX
#include "Worker.hpp"
#include "Platform/Log.hpp"
#include "Peripheral/OrdinaryLcdHistory.hpp"
#include "Plugins.hpp"
#include "Platform/Clock.hpp"
#include "WorkerPipe.hpp"
#include <atomic>
#include <thread>
#include <deque>
#include <mutex>
#include "Subscriptions.hpp"
#include "ModelConfig.h"
#ifdef __ANDROID__
#include "Platform/AndroidPlatform.hpp"
#endif
#ifdef CASIOEMU_SERVER_ONLINE
#include "StartupUi/OnlineModelPackage.h"
#endif

namespace casioemu::server {
struct Worker {
	std::atomic<bool> stopping{false};
	WorkerPipe link;
	std::mutex mutex;
	std::deque<Json> queue;
	explicit Worker(const std::string& endpoint) {
		if(!link.inherit(endpoint)) throw std::runtime_error("Invalid worker pipes");
	}

#ifdef __ANDROID__
    explicit Worker(WorkerPipe pipes):link(std::move(pipes)) {}
#endif

    bool send(const Json& value) {
		auto bytes = Json::to_msgpack(value);
		return link.send(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	bool sendUpdate(uint64_t channel, uint8_t id, const Json& value) {
		std::string packet(1,wire::stream);
		packet.append(reinterpret_cast<const char*>(&channel),sizeof(channel));
		packet.push_back(static_cast<char>(id));
		auto data=Json::to_msgpack(value);
		packet.append(reinterpret_cast<const char*>(data.data()),data.size());
		return link.send(packet.data(),packet.size());
	}

	bool debug(NativeSession& core, Plugins& plugins, const Json& cmd) {
		const auto& op = cmd[2];
		std::string error;
		Json data;
		if (op=="tool") {
			try {
				if (cmd[3]=="plugins" && cmd.size()==5) data=plugins.tabs();
				else if (cmd[3]=="plugin" && cmd.size()==7)
					data=plugins.action(cmd[4],Json::parse(cmd[5].get_ref<const std::string&>()));
				else data=core.request(cmd);
			}
			catch (const std::exception&) { error="invalid"; }
		}
		else if (op != "read" && !core.paused()) error = "running";
		else if (op == "step" && !core.step()) error = "idle";
		else if (op == "write" && !core.debugger.write(cmd[3],cmd[4])) error = "invalid";
		if (error.empty() && (op=="step" || op=="write")) core.tools.changed();
		const auto state = op=="tool" ? CpuSnapshot{} : core.debugger.snapshot();
		auto response=wire::debugReply(cmd,error,core.paused(),state.architecture,
			wire::registerRows(state.registers),std::move(data));
		auto reply=Json::to_msgpack(response);
		const uint64_t channel = cmd.back();
		std::string packet(1,wire::directed);
		packet.append(reinterpret_cast<const char*>(&channel),sizeof(channel));
		packet.append(reinterpret_cast<const char*>(reply.data()),reply.size());
		return link.send(packet.data(),packet.size());
	}

	void receive() {
		std::string raw;
		while (link.read(raw,wire::maxPacketBytes+16)) {
			auto cmd = Json::from_msgpack(raw, true, false);
			if (!cmd.is_array() || cmd.empty() || cmd[0] == wire::stop) break;
			std::lock_guard lock(mutex);
			if (queue.size() > 1024) break;
			queue.push_back(std::move(cmd));
		}
		stopping = true;
	}

	int run(const char* executable) {
		std::string path, error, diagnostic;
		if (!link.read(path)) return 1;
		std::string initial;
		if (!link.read(initial,256)) return 1;
		const auto settings=Json::from_msgpack(initial);
		if (settings.at(0)!=wire::lcdSettings) return 1;
		auto fps=settings.at(1).at("fps").get<unsigned>();
		lcd_platform::ghosting=settings.at(1).at("ghosting").get<bool>();
		ModelInfo model{};
		std::shared_ptr<ModelResourceStore> resources;
#ifdef CASIOEMU_SERVER_ONLINE
		if (!path.empty() && path.front()=='\0') {
			auto end=path.find('\0',1);
			if (end==std::string::npos || end>81) return 1;
			auto id=path.substr(1,end-1);
			resources=LoadOnlineModelPackage(Bytes(path.begin()+end+1,path.end()),id);
			path.clear();
			if (!LoadModelInfoFromResourceStore(*resources,model,&error,&diagnostic)) throw ModelDiagnosticError(error,diagnostic);
		} else
#endif
		if (!LoadModelInfoFromFolder(path,model,nullptr,&error,true,&diagnostic)) throw ModelDiagnosticError(error,diagnostic);
        NativeSession core(model, path, std::move(resources));
#ifdef __ANDROID__
        core.setVibration([](unsigned ms){android::Vibrate(ms);});
        bool background=false, resumeAfterBackground=false;
#endif
		logger::Info("Worker","Model initialized; hardware %d",model.hardware_id);
		std::deque<Json> pending;
		std::set<int> requestedKeys, scriptKeys, clientKeys;
		Plugins plugins(executable,"instance",[&](const std::string& method,const Json& args,const CE_Stream*) -> Json {
            if (method=="pause") {
#ifdef __ANDROID__
                if (background) resumeAfterBackground=!args.get<bool>();
                else
#endif
                core.pause(args.get<bool>());
				return nullptr;
			}
			if (method=="hardware") return core.devices.hardware();
			if (method=="irq") {
				core.devices.configure("irq",args.get<uint32_t>());
				core.tools.changed();
				return nullptr;
			}
			if (method=="memory") {
				return core.tools.memoryByte(args.at("address"),args.value("value",-1));
			}
			if (method=="release") {
				for (int code:requestedKeys) pending.push_back({wire::key,code,false,true});
				requestedKeys.clear();
				return nullptr;
			}
            if (method=="key") {
#ifdef __ANDROID__
                if(background)return nullptr;
#endif
				const bool ti=model.hardware_id==HW_TI_MATH_PRINT;
				for (const auto& button:model.buttons) {
					const int code=button.kiko;
					if (code<0 || code>255) continue;
					const int col=ti?((code+7)&7):(code&15);
					int row=ti?code>>3:code>>4;
					if (ti && col==7 && row>0) --row;
					if (args.contains("code") ? args.at("code")!=code :
						args.at("ki")!=col || args.at("ko")!=row) continue;
					const bool down=args.at("down");
					if (down ? requestedKeys.insert(code).second : requestedKeys.erase(code)>0)
						pending.push_back({wire::key,code,down,true});
					return nullptr;
				}
				throw std::invalid_argument("Unknown key");
			}
			if (method!="cpu") throw std::invalid_argument("Unknown operation");
			auto state=core.debugger.snapshot();
			return {{"architecture",state.architecture},{"paused",core.paused()},
				{"registers",wire::registerRows(state.registers)}};
		}, &core.events());
		if (!send(wire::describe(model,core.width,core.height,core.screen->GetStatusAlphaCount(),
			[&](int i) { return core.screen->StatusSpriteName(i); },core.buzzer!=nullptr))) return 1;
		auto descriptor = FindHardwareDescriptor(model.hardware_id);
		if (!descriptor) return 1;
		std::thread input([this] { receive(); });
		Bytes pixels, icons;
		bool paused = false;
		uint64_t seq = 0, lcdTick = 0, settleUntil = 0, resetId = 0;
		Subscriptions subscriptions;
		std::set<int> held;
		while (!stopping) {
			{
				std::lock_guard lock(mutex);
				if (pending.size() + queue.size() > 1024) break;
				while (!queue.empty()) {
					pending.push_back(std::move(queue.front()));
					queue.pop_front();
				}
			}
			auto now = casioemu::platform::Milliseconds();
			auto version=core.tools.version();
			bool changed=false;
            // Natural pipe buffering can deliver a complete short tap in
            // one turn. If real clock work is due, give the guest a small
            // execution safe point between opposite edges, never invent
            // cycles or wait for a timer. Simultaneous downs remain a chord.
            std::set<int> newDowns;
            bool released=false;
            const auto inputWorkDeadline=now+8;
			while (!pending.empty()) {
				const auto& c = pending.front();
#ifdef __ANDROID__
                if (c[0]==wire::mobileForeground) {
                    const bool active=c[1];
                    if (!active && !background) {
                        resumeAfterBackground=!core.paused();
                        background=true;
                        core.pause(true);
                        core.releaseAll();
                        held.clear(); requestedKeys.clear(); scriptKeys.clear(); clientKeys.clear();
                        newDowns.clear();released=false;
                        core.persistStorage();
                    } else if (active && background) {
                        background=false;
                        if (resumeAfterBackground) core.pause(false);
                    }
                    changed=true;
                    pending.pop_front();
                    continue;
                }
#endif
                if (c[0]==wire::lcdSettings) {
					fps=c[1].at("fps").get<unsigned>();
					const bool ghosting=c[1].at("ghosting");
					if (ghosting!=lcd_platform::ghosting) {
						ordinary_lcd_history::UntrackedChange change;
						lcd_platform::ghosting=ghosting;
					}
					changed=true;
					pending.pop_front();
					continue;
				}
				if (c[0]==wire::subscribe || c[0]==wire::unsubscribe || c[0]==wire::detach) {
					if(c[0]==wire::detach) core.devices.detach(c.back().get<uint64_t>());
					subscriptions.configure(c);
					pending.pop_front();
					continue;
				}
				if (c[0] == wire::debug) {
					if (!debug(core,plugins,c)) stopping = true;
					if(core.restored){
						core.restored=false;
						held.clear(); requestedKeys.clear(); scriptKeys.clear(); clientKeys.clear();
                        newDowns.clear();released=false;
						++resetId;
					}
					if (version!=core.tools.version()) changed = true;
					pending.pop_front();
					continue;
				}
				if (c[0] == wire::key) {
					int code = c[1];
#ifdef __ANDROID__
                    if (background) {pending.pop_front();continue;}
#endif
                    auto& owner=c.size()==4 ? scriptKeys : clientKeys;
					auto& other=c.size()==4 ? clientKeys : scriptKeys;
                    const bool down=c[2].get<bool>();
                    const bool ownerChanged=down?owner.insert(code).second:owner.erase(code)>0;
                    if(ownerChanged && !other.contains(code)) {
                        const auto safeNow=platform::Milliseconds();
                        if(((down && released)||(!down && newDowns.contains(code))) &&
                           safeNow<inputWorkDeadline && core.cpuDue(safeNow)) {
                            const bool wasPaused=core.paused();
                            core.pump(safeNow,plugins.hasHooks(),1);
                            if(!wasPaused&&core.paused())core.tools.stopped();
                            newDowns.clear();
                            released=false;
                        }
                        // The keyboard handles each real contact independently.
                        // No wall-clock FIFO, inter-stroke gap or delayed dispatch.
                        core.key(uint8_t(code),down);
                        if(down)newDowns.insert(code);
                        else {newDowns.erase(code);released=true;}
                        if(core.keyPressed(uint8_t(code)))held.insert(code);
                        else held.erase(code);
                    }
                } else if (c[0] == wire::pause) {
#ifdef __ANDROID__
                    if (background) resumeAfterBackground=!c[1].get<bool>();
                    else
#endif
                    core.pause(c[1]);
                }
				else if (c[0] == wire::reset) {
					core.reset();
					held.clear(); requestedKeys.clear(); scriptKeys.clear(); clientKeys.clear();
                    newDowns.clear();released=false;
					++resetId;
				}
				pending.pop_front();
				changed = true;
			}
            // Input/control is applied first; simulation must yield
            // periodically even when the requested CPS is beyond this CPU.
            const auto wasPaused=core.paused();
            const bool cpuBusy=core.pump(platform::Milliseconds(),plugins.hasHooks());
            now=platform::Milliseconds();
            plugins.tick(now);
            if (!wasPaused && core.paused()) core.tools.stopped();
            changed=changed || version!=core.tools.version();
            now=platform::Milliseconds();
            // HostTick can complete the shared keyboard's per-contact minimum
            // press after an early physical up. Report the actual matrix state.
            for(auto it=held.begin();it!=held.end();) {
                if(!core.keyPressed(uint8_t(*it))) {
                    it=held.erase(it);
                    changed=true;
                } else ++it;
            }
			auto errors=plugins.takeFailures();
			if (!errors.is_null()) {
				auto packet=wire::pluginStatus+errors.dump(-1,' ',false,Json::error_handler_t::replace);
				if (!link.send(packet.data(),packet.size())) break;
			}
			core.tools.finishBatch();
			const auto tick = uint64_t(now)*fps/1000;
			// LCD response can still settle after a pause or single step.
			if (changed) settleUntil=now+500;
			if (!seq || changed || (tick!=lcdTick && (!core.paused() || now<settleUntil))) {
				lcdTick = tick;
				core.capture();
				if (changed || pixels != core.pixels || icons != core.status || paused != core.paused()) {
					pixels = core.pixels;
					icons = core.status;
					paused = core.paused();
					if (!send(wire::displayFrame(++seq,paused,pixels,icons,held,resetId,core.tools.version()))) break;
				}
			}
			if (!subscriptions.publish(core,plugins,now,
				[this](auto channel,auto id,const Json& update){ return sendUpdate(channel,id,update); })) break;
            // A time slice is a cooperation point, not a throttle: check
            // new input and execute the next due work immediately under load.
            if(cpuBusy)std::this_thread::yield();
            else casioemu::platform::SleepMs(1);
		}
		link.output.close();
		input.join();
		return 0;
	}
};

int runWorker(const std::string& endpoint, const char* executable) {
	return Worker(endpoint).run(executable);
}
#ifdef __ANDROID__
int runWorker(WorkerPipe link,const char* executable) {
    return Worker(std::move(link)).run(executable);
}
#endif
}
