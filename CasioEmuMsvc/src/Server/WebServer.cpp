#define NOMINMAX
#include "Platform/Clock.hpp"
#include "../../../McpPlugin/httplib.h"
#include "../../../McpPlugin/json.hpp"
#include "API/NativeSession.hpp"
#include "ModelConfig.h"
#include "LocalModelEditor.hpp"
#include "Chipset/ModelFirmware.hpp"
#include "Peripheral/EpsScreen.hpp"
#include "Ext/3rd_licenses.h"
#include "Ext/Romu.h"
#include "Ext/RomPackage.h"
#include <sstream>
#include <fstream>
#include "tinyxml2/tinyxml2.h"
#include "CoreProcess.hpp"
#ifdef CASIOEMU_SERVER_ONLINE
#include "StartupUi/OnlineModelPackage.h"
#include "StartupUi/OnlineModelClient.h"
#include "StartupUi/UpdateChecker.h"
#endif
#include "Subscriptions.hpp"
#include <array>
#include <charconv>
#include <cctype>
#include <limits>
#include <csignal>
#include <deque>
#include <set>
#include <random>

namespace {
using namespace casioemu;
using Json = nlohmann::json;
using Socket = httplib::ws::WebSocket;
namespace fs = std::filesystem;
using namespace std::chrono_literals;
std::atomic<bool> stopping{false};
static_assert(std::atomic<bool>::is_always_lock_free);
void stopServer(int) { stopping.store(true); }

std::string newPresentationRevision() {
	static std::atomic<uint64_t> serial{static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count())};
	return std::to_string(serial.fetch_add(1,std::memory_order_relaxed));
}

// Separate local/native validation from the HTTP MIME allowlist. An image
// usable by the native frontend need not be browser-served (e.g. TIFF, PNM).
struct PanelFile {
	std::shared_ptr<std::ifstream> file;
	size_t size=0;
	std::array<char,512> head{};
	std::string_view tag() const { return {head.data(),std::min(size,head.size())}; }
	explicit PanelFile(const fs::path& path) {
		std::error_code ec;
		if (!fs::is_regular_file(path,ec)) return;
		file=std::make_shared<std::ifstream>(path,std::ios::binary|std::ios::ate);
		const auto end=file->tellg();
		if (end<=0 || static_cast<std::uintmax_t>(end)>(std::numeric_limits<size_t>::max)()) return;
		file->seekg(0);
		size=static_cast<size_t>(end);
		if (!file->read(head.data(),tag().size())) size=0;
	}
	uint32_t number(size_t position, size_t bytes, bool bigEndian) const {
		uint32_t value=0;
		for (size_t i=0;i<bytes;++i) value=(value<<8)|uint8_t(head[position+(bigEndian?i:bytes-i-1)]);
		return value;
	}
	const char* rasterMime() const {
		const auto h=tag();
		if (h.starts_with("\x89PNG\r\n\x1A\n")) return "image/png";
		if (h.starts_with("\xFF\xD8\xFF")) return "image/jpeg";
		if (h.starts_with("GIF87a") || h.starts_with("GIF89a")) return "image/gif";
		if (h.size()>=18 && h.starts_with("BM")) {
			const auto offset=number(10,4,false), dibSize=number(14,4,false);
			if (dibSize>=12 && offset>=14 && dibSize<=offset-14 && offset<size) return "image/bmp";
		}
		if (h.starts_with("RIFF") && h.size()>=12 && h.substr(8,4)=="WEBP") return "image/webp";
		if (h.size()>=16 && h.substr(4,4)=="ftyp" && (h.substr(8,4)=="avif" || h.substr(8,4)=="avis")) return "image/avif";
		if (h.size()>=22 && h.starts_with(std::string_view("\0\0\x01\0",4))) return "image/x-icon";
		return nullptr;
	}
	bool maybeXml() const {
		auto prefix=tag();
		if (prefix.starts_with("\xEF\xBB\xBF")) prefix.remove_prefix(3);
		const auto start=prefix.find_first_not_of(" \r\n\t");
		return start==std::string_view::npos || prefix[start]=='<';
	}
	std::string svg() const {
		if (!size || !maybeXml()) return {};
		std::string contents(size,'\0');
		file->seekg(0);
		if (!file->read(contents.data(),size)) return {};
		tinyxml2::XMLDocument xml;
		if (xml.Parse(contents.data(),contents.size())!=tinyxml2::XML_SUCCESS) return {};
		const auto* root=xml.RootElement();
		if (!root || (std::string_view(root->Name())!="svg" && !std::string_view(root->Name()).ends_with(":svg"))
			|| root->NextSiblingElement()) return {};
		return contents;
	}
	bool jpegFrame() const {
		file->seekg(2);
		while (file->get()==0xff) {
			int marker;
			do { marker=file->get(); } while (marker==0xff);
			if (marker<0 || marker==0xd9 || marker==0xda) return false; // No frame header.
			if (marker==1 || (marker>=0xd0 && marker<=0xd7)) continue;
			const int high=file->get(), low=file->get();
			if (high<0 || low<0) return false;
			const auto length=unsigned((high<<8)|low);
			const auto at=static_cast<std::uintmax_t>(file->tellg());
			if (length<2 || at>size || length-2>size-at) return false;
			if (marker>=0xc0 && marker<=0xcf && marker!=0xc4 && marker!=0xc8 && marker!=0xcc) {
				if (length<8) return false;
				std::array<unsigned char,6> frame{};
				return bool(file->read(reinterpret_cast<char*>(frame.data()),frame.size()))
					&& (frame[3]||frame[4]) && frame[5];
			}
			file->seekg(length-2,std::ios::cur);
		}
		return false;
	}
	bool pnmHeader() const {
		file->seekg(2);
		const auto field=[&]() -> uint32_t {
			for (;;) {
				const int c=file->peek();
				if (c=='#') { file->ignore((std::numeric_limits<std::streamsize>::max)(),'\n'); continue; }
				if (c!=EOF && std::isspace(static_cast<unsigned char>(c))) { file->get(); continue; }
				break;
			}
			uint64_t value=0;
			while (file->peek()>='0' && file->peek()<='9') {
				value=value*10+unsigned(file->get()-'0');
				if (value>UINT32_MAX) return 0;
			}
			return static_cast<uint32_t>(value);
		};
		return field() && field() && ((head[1]=='1'||head[1]=='4') || field());
	}
	bool structurallyValidRaster(const char* mime) const {
		const std::string_view type=mime;
		if (type=="image/png") {
			const auto h=tag();
			if (size<33 || number(8,4,true)!=13 || h.substr(12,4)!="IHDR"
				|| !number(16,4,true) || !number(20,4,true)) return false;
			bool hasPixels=false;
			for (size_t at=33; size-at>=12;) {
				std::array<unsigned char,8> chunk{};
				file->seekg(at);
				if (!file->read(reinterpret_cast<char*>(chunk.data()),chunk.size())) return false;
				uint32_t length=0;
				for (int i=0;i<4;++i) length=(length<<8)|chunk[i];
				if (length>size-at-12) return false;
				const std::string_view kind(reinterpret_cast<const char*>(chunk.data()+4),4);
				if (kind=="IDAT" && length) hasPixels=true;
				if (kind=="IEND") return hasPixels && length==0;
				at+=length+12;
			}
			return false;
		}
		if (type=="image/gif") return size>=14 && number(6,2,false) && number(8,2,false);
		if (type=="image/webp") return size>=20 && number(4,4,false)<=size-8 && tag().substr(12,3)=="VP8";
		if (type=="image/jpeg") return jpegFrame();
		if (type=="image/bmp") return size>=26 && (number(14,4,false)==12
			? number(18,2,false)&&number(20,2,false) : number(18,4,false)&&number(22,4,false));
		if (type=="image/x-icon") return number(4,2,false)!=0;
		return true; // AVIF is identified by its image container brand.
	}
	bool possiblyNativeImage(const fs::path& path) const {
		using namespace std::literals::string_view_literals;
		if (!size) return false;
		if (const auto mime=rasterMime()) return structurallyValidRaster(mime);
		const auto h=tag();
		if (h.starts_with("BM") || h.starts_with("GIF8") || h.starts_with("RIFF")) return false;
		if (h.size()>4 && h[0]=='P' && h[1]>='1' && h[1]<='6') return pnmHeader();
		if (h.starts_with("/* XPM */") || h.starts_with("P7 332")) return true;
		// Match the native SDL_image formats independently of HTTP support.
		if (h.size()>=8 && (h.starts_with("II*\0"sv) || h.starts_with("MM\0*"sv)
			|| h.starts_with("II+\0"sv) || h.starts_with("MM\0+"sv))) return true; // TIFF / BigTIFF
		if (h.size()>=22 && h.starts_with("\0\0\x02\0"sv)) return number(4,2,false)!=0; // CUR
		if (h.size()>14 && h.starts_with("gimp xcf ")) return true;
		if (h.size()>=18 && h.starts_with("qoif"))
			return number(4,4,true) && number(8,4,true) && (head[12]==3 || head[12]==4);
		if (h.size()>12 && h.starts_with("FORM") && (h.substr(8,4)=="PBM " || h.substr(8,4)=="ILBM")) return true;
		if (h.size()>128 && uint8_t(h[0])==10 && uint8_t(h[1])==5 && uint8_t(h[2])<=1)
			return number(8,2,false)>=number(4,2,false) && number(10,2,false)>=number(6,2,false); // PCX
		if (h.size()>12 && (h.starts_with("\xff\x0a"sv) || h.starts_with("\0\0\0\x0cJXL \r\n\x87\n"sv))) return true;

		// ImageIO also handles these native-only containers. Recognize their
		// content even on the graphics-free build, without serving such files.
		if (h.size()>12 && (h.starts_with("8BPS") || h.starts_with("icns") || h.starts_with("%PDF-")
			|| h.starts_with("\0\0\0\x0c" "jP  \r\n\x87\n"sv) || h.starts_with("\xff\x4f\xff\x51"sv)
			|| h.starts_with("\x76\x2f\x31\x01"sv) || h.starts_with("FUJIFILMCCD-RAW ")
			|| h.starts_with("#?RADIANCE") || h.starts_with("#?RGBE"))) return true;
		if (h.size()>=16 && h.substr(4,4)=="ftyp") {
			const auto end=std::min<size_t>(number(0,4,true),h.size());
			for (size_t i=8;i+4<=end;i+=4) if (i!=12) {
				const auto brand=h.substr(i,4);
				if (brand=="avif" || brand=="avis" || brand=="heic" || brand=="heix" || brand=="hevc"
					|| brand=="hevx" || brand=="mif1" || brand=="msf1" || brand=="crx ") return true;
			}
		}
		if (maybeXml()) return !svg().empty();
		// TGA is deliberately magicless; SDL dispatches it by extension.
		auto extension=path.extension().string();
		std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
		return extension==".tga" && h.size()>=18 && (uint8_t(h[2])==1 || uint8_t(h[2])==2 || uint8_t(h[2])==3 ||
			uint8_t(h[2])==9 || uint8_t(h[2])==10 || uint8_t(h[2])==11)
			&& number(12,2,false) && number(14,2,false);
	}
};

void localPanel(const fs::path& path, httplib::Response& res) {
	// Only saved model references reach this function; never serve generic files.
	res.status=404;
	PanelFile panel(path);
	if (!panel.size) return;
	if (const char* mime=panel.rasterMime()) {
		res.set_content_provider(panel.size,mime,[file=panel.file](size_t offset,size_t length,httplib::DataSink& sink) {
			file->clear();
			file->seekg(offset);
			std::array<char,64*1024> block{};
			while (length) {
				const auto count=std::min(block.size(),length);
				if (!file->read(block.data(),count) || !sink.write(block.data(),count)) return false;
				length-=count;
			}
			return true;
		});
	}
	else {
		auto svg=panel.svg();
		if (svg.empty()) return;
		res.set_content(std::move(svg),"image/svg+xml");
	}
	res.status=200;
	res.set_header("Cache-Control","no-store");
	res.set_header("Content-Security-Policy","sandbox; default-src 'none'; style-src 'unsafe-inline'; img-src data:");
	res.set_header("X-Content-Type-Options","nosniff");
}

void validateEditedResources(const fs::path& folder, const ModelInfo& m) {
	using local_editor::Invalid;
	const auto resourceSize=[&](const std::string& name,const char* field) {
		std::error_code error;
		const auto path=folder/name;
		if (name.empty() || !fs::is_regular_file(path,error)) throw Invalid("asset",field);
		std::ifstream source(path,std::ios::binary|std::ios::ate);
		const auto end=source.tellg();
		if (end<0) throw Invalid("asset",field);
		return static_cast<std::uintmax_t>(end);
	};
	if (m.interface_path.empty() || !PanelFile(folder/m.interface_path).possiblyNativeImage(folder/m.interface_path))
		throw Invalid("panel-image","interfacePath");
	const auto romSize=resourceSize(m.rom_path,"romPath");
	if (!romSize || (m.hardware_id==HW_TI_MULTI_VIEW && !ValidT4xRomSize(romSize)))
		throw Invalid("rom-format","romPath");
	if (m.hardware_id==HW_FX_5800P) {
		if (m.flash_path.empty() || resourceSize(m.flash_path,"flashPath")!=Fx5800PFlashBytes)
			throw Invalid("flash-fx5800p","flashPath");
	}
	else if (IsEpsFamily(m.hardware_id)) {
		const bool unpacked=UnpackedEpsRom(m);
		if (!ValidEpsRomSize(romSize,unpacked)) throw Invalid("rom-format","romPath");
		if (unpacked) {
			std::vector<unsigned char> data(static_cast<size_t>(romSize));
			std::ifstream rom(folder/m.rom_path,std::ios::binary);
			if (!rom.read(reinterpret_cast<char*>(data.data()),data.size()) || !ValidEpsNibbles(data))
				throw Invalid("rom-format","romPath");
		}
		if (!m.flash_path.empty() && resourceSize(m.flash_path,"flashPath")<EpsFlashBytes)
			throw Invalid("flash-eps","flashPath");
		const auto spec=GetEpsScreenSpec(static_cast<HardwareId>(m.hardware_id),m.screen_width,m.screen_height);
		if (!NativeSession::ValidLcdDimensions(spec.export_width,spec.export_height,IsEpsSegmentLcd(m.hardware_id)))
			throw Invalid("screen","hardware");
	}
	if (!m.sprites.count("rsd_interface") || (!m.sprites.count("rsd_pixel") && m.hardware_id!=HW_SOLARII))
		throw Invalid("screen","hardware");
}

Json rect(Rect r) { return {r.x, r.y, r.w, r.h}; }

Json describe(const ModelInfo& model, const NativeSession& core) {
	const auto& face = model.sprites.at("rsd_interface");
	// Segmented Solar II models can consist entirely of status sprites.
	const SpriteInfo empty{};
	const auto& pixel = model.sprites.count("rsd_pixel") ? model.sprites.at("rsd_pixel") : empty;
	Json keys = Json::array(), icons = Json::array();
	std::string defs;
	for (const auto& button : model.buttons) {
		keys.push_back({button.kiko, button.keyname, rect(button.rect), button.svg_shape});
		if (defs.empty()) defs = button.svg_defs;
	}
	for (int i = 0; i < core.screen->GetStatusAlphaCount(); ++i) {
		const char* name = core.screen->StatusSpriteName(i);
		if (!name || !model.sprites.count(name)) { icons.push_back(nullptr); continue; }
		const auto& sprite = model.sprites.at(name);
		icons.push_back({rect(sprite.src), rect(sprite.dest), sprite.svg_shape, name});
	}
	const auto& ink = model.ink_color;
	return {"model", 1, model.model_name, rect(face.src), rect(face.dest), keys,
		core.width, core.height, rect(pixel.src), rect(pixel.dest), icons,
		!model.board_path.empty(), defs, {ink.r,ink.g,ink.b}, {{"subscriptions",true},{"buzzer",core.buzzer != nullptr}}};
}

using Bytes = std::vector<uint8_t>;
// Private worker link: normal messages start with a MessagePack array header.
// Prefix directed replies with a channel, stripped before browser delivery.
constexpr char directed = 'D', stream = 'S';
struct Worker {
	httplib::ws::WebSocketClient link;
	std::mutex mutex;
	std::deque<Json> queue;
	explicit Worker(const std::string& endpoint) : link("ws://127.0.0.1:" + endpoint) {}

	bool send(const Json& value) {
		auto bytes = Json::to_msgpack(value);
		return link.send(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	bool sendUpdate(uint64_t channel, uint8_t id, const Json& value) {
		std::string packet(1,stream);
		packet.append(reinterpret_cast<const char*>(&channel),sizeof(channel));
		packet.push_back(static_cast<char>(id));
		auto data=Json::to_msgpack(value);
		packet.append(reinterpret_cast<const char*>(data.data()),data.size());
		return link.send(packet.data(),packet.size());
	}

	bool debug(NativeSession& core, const Json& cmd) {
		const auto& op = cmd[2];
		std::string error;
		Json data;
		if (op=="tool") {
			try { data=core.request(cmd); }
			catch (const std::exception&) { error="invalid"; }
		}
		else if (op != "read" && !core.paused()) error = "running";
		else if (op == "step" && !core.step()) error = "idle";
		else if (op == "write" && !core.debugger.write(cmd[3],cmd[4])) error = "invalid";
		if (error.empty() && (op=="step" || op=="write")) core.tools.changed();
		const auto state = op=="tool" ? CpuSnapshot{} : core.debugger.snapshot();
		Json regs = Json::array();
		for (const auto& r : state.registers) regs.push_back({r.name,r.value,r.mask});
		Json response={"debug",cmd[1],error,core.paused(),state.architecture,regs};
		if (op=="tool") response.push_back(std::move(data));
		auto reply=Json::to_msgpack(response);
		const uint64_t channel = cmd.back();
		std::string packet(1,directed);
		packet.append(reinterpret_cast<const char*>(&channel),sizeof(channel));
		packet.append(reinterpret_cast<const char*>(reply.data()),reply.size());
		return link.send(packet.data(),packet.size());
	}

	void receive() {
		std::string raw;
		while (link.read(raw) == httplib::ws::Binary) {
			auto cmd = Json::from_msgpack(raw, true, false);
			if (!cmd.is_array() || cmd.empty() || cmd[0] == "stop") break;
			std::lock_guard lock(mutex);
			if (queue.size() > 1024) break;
			queue.push_back(std::move(cmd));
		}
		stopping = true;
	}

	int run() {
		link.set_tcp_nodelay(true);
		std::string path, error;
		if (!link.connect() || link.read(path) != httplib::ws::Binary) return 1;
		ModelInfo model{};
		std::shared_ptr<ModelResourceStore> resources;
#ifdef CASIOEMU_SERVER_ONLINE
		if (!path.empty() && path.front()=='\0') {
			auto end=path.find('\0',1);
			if (end==std::string::npos || end>81) return 1;
			auto id=path.substr(1,end-1);
			resources=LoadOnlineModelPackage(Bytes(path.begin()+end+1,path.end()),id);
			path.clear();
			if (!LoadModelInfoFromResourceStore(*resources,model,&error)) throw std::runtime_error(error);
		} else
#endif
		if (!LoadModelInfoFromFolder(path, model, nullptr, &error)) throw std::runtime_error(error);
		NativeSession core(model, path, std::move(resources));
		if (!send(describe(model, core))) return 1;
		auto descriptor = FindHardwareDescriptor(model.hardware_id);
		if (!descriptor) return 1;
		const auto interval = descriptor->timer_interval_ms;
		const auto minHold = std::max(2 * interval, descriptor->minimum_press_ms);
		std::thread input([this] { receive(); });
		Bytes pixels, icons;
		bool paused = false;
		uint64_t seq = 0, lcdTick = 0, settleUntil = 0, resetId = 0;
		Subscriptions subscriptions;
		std::set<int> held;
		std::array<uint64_t,256> releaseAfter{};
		std::deque<Json> pending;
		uint64_t nextStroke = 0;
		while (!stopping) {
			{
				std::lock_guard lock(mutex);
				if (pending.size() + queue.size() > 1024) break;
				while (!queue.empty()) {
					pending.push_back(std::move(queue.front()));
					queue.pop_front();
				}
			}
			const auto now = casioemu::platform::Milliseconds();
			auto version=core.tools.version();
			auto wasPaused=core.paused();
			core.pump(now);
			if (!wasPaused && core.paused()) core.tools.stopped();
			bool changed = version!=core.tools.version();
			while (!pending.empty()) {
				const auto& c = pending.front();
				if (c[0]=="subscribe" || c[0]=="unsubscribe" || c[0]=="detach") {
					if(c[0]=="detach") core.devices.detach(c.back().get<uint64_t>());
					subscriptions.configure(c);
					pending.pop_front();
					continue;
				}
				if (c[0] == "debug") {
					if (!debug(core,c)) stopping = true;
					if(core.restored){
						core.restored=false;
						held.clear();
						releaseAfter.fill(0);
						nextStroke=0;
						++resetId;
					}
					if (version!=core.tools.version()) changed = true;
					pending.pop_front();
					continue;
				}
				if (c[0] == "key") {
					int code = c[1];
					// Give the firmware a scan of short taps and the gap between
					// separate strokes. Overlapping downs form a chord immediately.
					if (c[2].get<bool>()) {
						if (held.empty() && now < nextStroke) break;
						held.insert(code);
						releaseAfter[code] = now + minHold;
					} else {
						if (now < releaseAfter[code]) break;
						held.erase(code);
						if (held.empty()) nextStroke = now + interval + 2;
					}
					core.key(uint8_t(code), c[2]);
				} else if (c[0] == "pause") core.pause(c[1]);
				else if (c[0] == "reset") {
					core.reset();
					held.clear();
					++resetId;
				}
				pending.pop_front();
				changed = true;
			}
			core.tools.finishBatch();
			const auto tick = now*60/1000;
			// LCD response can still settle after a pause or single step.
			if (changed) settleUntil=now+500;
			if (!seq || changed || (tick!=lcdTick && (!core.paused() || now<settleUntil))) {
				lcdTick = tick;
				core.capture();
				if (changed || pixels != core.pixels || icons != core.status || paused != core.paused()) {
					pixels = core.pixels;
					icons = core.status;
					paused = core.paused();
					if (!send({"frame", ++seq, paused, Json::binary(pixels), Json::binary(icons), held, resetId, core.tools.version()})) break;
				}
			}
			if (!subscriptions.publish(core,now,version!=core.tools.version(),
				[this](auto channel,auto id,const Json& update){ return sendUpdate(channel,id,update); })) break;
			casioemu::platform::SleepMs(1);
		}
		link.close();
		input.join();
		return 0;
	}
};

// One connection to an isolated native worker per model directory. Each browser
// holds its own keys. Only first-down and last-up reach the emulated matrix.
struct Instance {
	fs::path panel; // Launch-time reference; editing a model does not replace it.
	Json presentation; // Immutable launch-time name and dimensions.
	std::mutex mutex;
	std::condition_variable changed;
	Socket* worker = nullptr; // valid only under mutex during attach()
	std::string ticket;
	std::string hello;
	std::shared_ptr<const std::string> latest;
	struct Replies {
		std::deque<std::string> packets;
		std::map<uint8_t,std::string> updates; // Only the latest unsent snapshot per slot.
		size_t outstanding = 0;
	};
	uint64_t nextChannel = 0;
	std::map<uint64_t,Replies> channels;
	std::map<int, int> owners;
	uint64_t generation = 0;
	std::set<int> validKeys;
	bool closing = false, exited = false;
	std::function<void()> cancelProcess;

	void stop() {
		std::lock_guard lock(mutex);
		if (worker && !closing) {
			auto bytes = Json::to_msgpack({"stop"});
			worker->send(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		}
		closing = true;
		changed.notify_all();
	}

	void attach(Socket& ws, const std::string& token, const std::string& path) {
		{
			std::lock_guard lock(mutex);
			if (closing || ticket != token || worker) return;
			ticket.clear();
			if (!ws.send(path.data(), path.size())) return;
			worker = &ws;
		}
		std::string raw;
		while (ws.read(raw) == httplib::ws::Binary) {
			std::lock_guard lock(mutex);
			if (hello.empty()) hello = std::move(raw);
			else if (raw.size()>1+sizeof(uint64_t) && (raw.front()==directed || raw.front()==stream)) {
				uint64_t channel;
				std::memcpy(&channel,raw.data()+1,sizeof(channel));
				auto it = channels.find(channel);
				if (it == channels.end()) continue;
				if (raw.front()==stream) {
					const auto id=static_cast<uint8_t>(raw[1+sizeof(channel)]);
					it->second.updates[id]=raw.substr(2+sizeof(channel));
				} else it->second.packets.emplace_back(raw.substr(1+sizeof(channel)));
			}
			else latest = std::make_shared<const std::string>(std::move(raw));
			changed.notify_all();
		}
		std::lock_guard lock(mutex);
		worker = nullptr;
		closing = true;
		changed.notify_all();
	}

	void forward(const Json& msg) {
		if (!worker || closing) return;
		auto bytes = Json::to_msgpack(msg);
		worker->send(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	void key(std::set<int>& held, int code, bool down) {
		if (!validKeys.count(code)) return;
		if (down) {
			if (!held.insert(code).second || ++owners[code] > 1) return;
		} else if (!held.erase(code) || --owners[code] > 0) return;
		forward({"key",code,down});
	}

	void client(Socket& ws) {
		{
			std::unique_lock lock(mutex);
			changed.wait_for(lock, 12s, [&] { return closing || !hello.empty(); });
			if (closing || hello.empty()) return;
		}
		if (!ws.send(hello.data(), hello.size())) return;
		std::set<int> held;
		uint64_t seen = 0;
		bool done = false;
		std::unique_lock registration(mutex);
		const auto channel = ++nextChannel;
		auto& replies = channels[channel];
		registration.unlock();
		std::thread writer([&] {
			std::shared_ptr<const std::string> sent;
			for (;;) {
				std::unique_lock lock(mutex);
				changed.wait(lock, [&] { return done || closing || latest != sent || !replies.packets.empty() || !replies.updates.empty(); });
				if (done) return;
				if (closing) {
					lock.unlock();
					ws.close();
					return;
				}
				// Never hold the instance lock during browser I/O. Drain one
				// bounded batch so replies, display and streams all make progress.
				std::deque<std::string> packets;
				packets.swap(replies.packets);
				replies.outstanding-=packets.size();
				const bool display=sent!=latest;
				sent=latest;
				std::map<uint8_t,std::string> updates;
				updates.swap(replies.updates);
				lock.unlock();
				for (const auto& reply:packets)
					if (!ws.send(reply.data(),reply.size())) return;
				if (display && !ws.send(sent->data(),sent->size())) return;
				for (const auto& [id,update]:updates)
					if (!ws.send(update.data(),update.size())) return;
			}
		});
		std::string raw;
		while (ws.read(raw) == httplib::ws::Binary) {
			if (raw.size() > 256*1024+128) break;
			const auto msg = Json::from_msgpack(raw, true, false);
			if (!msg.is_array() || msg.empty()) break;
			const bool largeTool = msg.size()>=5 && msg[0]=="debug" && msg[2]=="tool" &&
				((msg[3]=="snapshotChunk" && msg.size()==6 && msg[5].is_binary()) ||
				 (msg[3]=="snapshotSave" && msg.size()==6 && msg[5].is_string() && raw.size()<=1024) ||
				 (msg[3]=="ropInject" && msg.size()==6 && msg[5].is_binary()) ||
				 (msg[3]=="ropLoad" && msg.size()==5 && msg[4].is_binary()) ||
				 (msg[3]=="ropCustomLoad" && msg.size()==5 && msg[4].is_string()) ||
					 (msg[3]=="ropCompilerCompile" && (msg.size()==5 || msg.size()==6) && msg[4].is_string() &&
						(msg.size()==5 || (msg[5].is_number_unsigned() && msg[5]<=0xffffff))) ||
					 (msg[3]=="ropCompilerDatabaseLoad" && msg.size()==5 && msg[4].is_string()) ||
					 (msg[3]=="ropCompilerDatabaseLoadNamed" && msg.size()==6 && msg[4].is_string() && msg[5].is_string()));
			if(raw.size()>128 && !largeTool) break;
			std::lock_guard lock(mutex);
			if (closing) break;
			if (seen != generation) {
				held.clear();
				seen = generation;
			}
			if (msg[0] == "key" && msg.size() == 3 && msg[1].is_number_unsigned() &&
				msg[1] <= 255 && msg[2].is_boolean()) key(held, msg[1], msg[2]);
			else if (msg[0] == "release" && msg.size() == 1)
				while (!held.empty()) key(held, *held.begin(), false);
			else if (((msg[0]=="subscribe" && msg.size()>=5 && msg.size()<=8 &&
				msg[2].is_number_unsigned() && msg[2]<=UINT32_MAX &&
				msg[3].is_number_unsigned() && msg[3]>=1 && msg[3]<=60 && msg[4].is_string()) ||
				(msg[0]=="unsubscribe" && msg.size()==2)) &&
				msg[1].is_number_unsigned() && msg[1]<Subscriptions::slots) {
				replies.updates.erase(msg[1].get<uint8_t>());
				auto command=msg;
				command.push_back(channel);
				forward(command);
			}
			else if (msg[0] == "debug" && msg.size() >= 3 && msg[1].is_number_unsigned() &&
				msg[1] <= UINT32_MAX && ((msg.size()>=4 && msg[2]=="tool" && msg[3].is_string()) || (msg.size()==3 && (msg[2]=="read" || msg[2]=="step")) ||
				(msg.size()==5 && msg[2]=="write" && msg[3].is_string() &&
				msg[4].is_number_unsigned() && msg[4]<=UINT32_MAX))) {
				if (replies.outstanding >= 32) break;
				++replies.outstanding;
				auto command = msg;
				command.push_back(channel);
				forward(command);
			}
			else if (msg[0] == "pause" && msg.size() == 2 && msg[1].is_boolean()) forward(msg);
			else if (msg[0] == "reset" && msg.size() == 1) {
				owners.clear();
				++generation;
				forward(msg);
			}
			else break;
		}
		{
			std::lock_guard lock(mutex);
			if (seen == generation)
				while (!held.empty()) key(held, *held.begin(), false);
			forward({"detach",channel});
			done = true;
		}
		changed.notify_all();
		writer.join();
		std::lock_guard lock(mutex);
		channels.erase(channel);
	}
};

struct Entry {
	fs::path folder, image;
#ifdef CASIOEMU_SERVER_ONLINE
	std::string onlinePayload, renderedPanel, panelMime;
#endif
	Json info;
	std::set<int> keys;
	unsigned editorRevision=0;
	// Disk and launch operations serialize only within this model. Never wait
	// for this mutex while holding Catalog::mutex or the short state mutex.
	std::mutex operationMutex;
	std::mutex mutex;
	std::shared_ptr<Instance> current;
	bool retired=false;

	std::shared_ptr<Instance> get() {
		std::lock_guard lock(mutex);
		return current;
	}

	std::shared_ptr<Instance> start(const char* executable, const std::string& endpoint) {
		std::lock_guard operation(operationMutex);
		std::lock_guard lock(mutex);
		if (current) {
			std::lock_guard stateLock(current->mutex);
			if (!current->exited) return current;
			if (folder.empty()) return {};
		}
		if (retired) return {};
		auto instance = std::make_shared<Instance>();
		instance->validKeys = keys;
		instance->panel = image;
		instance->presentation={{"name",info.at("name")},{"width",info.at("width")},{"height",info.at("height")}};
		std::random_device random;
		for (int i = 0; i < 4; ++i) instance->ticket += std::to_string(random());
		if (!LaunchCore(executable, endpoint + instance->ticket, [instance] {
			std::lock_guard lock(instance->mutex);
			instance->closing = instance->exited = true;
			instance->changed.notify_all();
		}, folder.empty()? &instance->cancelProcess : nullptr)) return {};
		return current = instance;
	}
};

// Computed once per catalogue entry, never on the status poll.
Json inspectFirmware(const fs::path& folder, const ModelInfo& m) {
	Json result = {{"version",nullptr},{"checksum",{{"status","unavailable"},{"actual",nullptr},{"expected",nullptr}}}};
	auto& sum = result["checksum"];
	auto read = [&](const fs::path& relative, std::vector<byte>& bytes) {
		if (relative.empty()) return false;
		std::error_code error;
		auto path = fs::canonical(folder/relative,error);
		if (error || !fs::is_regular_file(path,error)) return false;
		auto n = fs::file_size(path,error);
		if (error || !n || n > 16*1024*1024) return false;
		std::ifstream in(path,std::ios::binary);
		bytes.resize(static_cast<size_t>(n));
		return bool(in.read(reinterpret_cast<char*>(bytes.data()),bytes.size()));
	};
	std::vector<byte> rom, flash;
	if (!read(m.rom_path,rom) || (!m.flash_path.empty() && !read(m.flash_path,flash))) return result;
	if (rom.size()<0x8000) return result;
	auto ri = rom_info(rom,flash,m.real_hardware);
	if (ri.ok) {
		std::string version(ri.ver, std::find(ri.ver,ri.ver+8,'\0'));
		if (!version.empty() && std::all_of(version.begin(),version.end(),[](unsigned char c){return c>=32 && c<127;}))
			result["version"] = version;
	}
	if (!ri.ok || ri.type==RomInfo::ES) sum["status"]="unsupported";
	else if (!m.real_hardware) sum["status"]="unchecked";
	else {
		sum["status"] = ri.real_sum==ri.desired_sum ? "match" : "mismatch";
		sum["actual"] = ri.real_sum;
		sum["expected"] = ri.desired_sum;
	}
	return result;
}

struct Catalog {
	mutable std::mutex mutex;
	std::map<std::string, std::shared_ptr<Entry>> entries;
	std::string selected;
	std::vector<std::pair<std::shared_ptr<Entry>,ModelInfo>> waitingForFirmware;
	// Import and directory rescan serialize at the caller; rescanning a known
	// directory also serializes with that model's editor, export and startup.
	std::string add(const fs::path& folder, bool initial, bool deferFirmware=false, bool rescan=false) {
		const auto canonical = fs::canonical(folder);
		uint64_t hash = 14695981039346656037ull;
		for (unsigned char c : canonical.string()) hash = (hash ^ c) * 1099511628211ull;
		const auto id = std::to_string(hash);
		auto previous=find(id);
		std::unique_lock<std::mutex> operation;
		if (previous) {
			if (previous->folder!=canonical) throw std::runtime_error("Model ID collision");
			if (!rescan) {
				if (initial) { std::lock_guard lock(mutex); selected=id; }
				return id;
			}
			operation=std::unique_lock(previous->operationMutex);
		}
		ModelInfo m{};
		std::string error;
		// Do not rewrite the cache while an existing worker may be starting.
		if (!LoadModelInfoFromFolder(folder,m,nullptr,&error,!rescan) ||
			!m.sprites.count("rsd_interface") || (!m.sprites.count("rsd_pixel") && m.hardware_id != HW_SOLARII) ||
			!fs::is_regular_file(folder/m.rom_path) || !fs::is_regular_file(folder/m.interface_path) ||
			(!m.flash_path.empty() && !fs::is_regular_file(folder/m.flash_path))) {
			if (initial) throw std::runtime_error("Cannot load model: " + error);
			return {};
		}
		auto& face = m.sprites.at("rsd_interface");
		auto entry = std::make_shared<Entry>();
		entry->folder = canonical;
		entry->image = entry->folder/m.interface_path;
		auto filename = folder.filename().u8string();
		entry->info = {{"id",id},{"name",m.model_name},{"folder",std::string(filename.begin(),filename.end())},
			{"width",face.dest.w},{"height",face.dest.h},{"source",rect(face.src)},
			{"board",!m.board_path.empty()},{"hardware",m.hardware_id},{"real",m.real_hardware},
			{"panelRevision",newPresentationRevision()}};
		if (deferFirmware)
			entry->info.update(Json{{"version",nullptr},{"checksum",{{"status","unchecked"},{"actual",nullptr},{"expected",nullptr}}}});
		else entry->info.update(inspectFirmware(folder,m));
		for (const auto& button : m.buttons) entry->keys.insert(button.kiko);
		std::lock_guard lock(mutex);
		if (previous) {
			// Keep identity/current worker; only the next-launch configuration
			// changes. operationMutex excludes retirement during preparation.
			std::lock_guard stateLock(previous->mutex);
			previous->info=std::move(entry->info);
			previous->image=std::move(entry->image);
			previous->keys=std::move(entry->keys);
			++previous->editorRevision;
		} else {
			if (deferFirmware) waitingForFirmware.emplace_back(entry,std::move(m));
			entries.try_emplace(id,std::move(entry));
		}
		if (initial) selected = id;
		return id;
	}

	void inspectWaiting(std::stop_token stop) {
		for (const auto& [entry, model]:waitingForFirmware) {
			if (stop.stop_requested()) break;
			try {
				auto info=inspectFirmware(entry->folder,model);
				std::lock_guard lock(mutex);
				std::lock_guard stateLock(entry->mutex);
				if (!entry->retired && !entry->editorRevision) entry->info.update(info);
			} catch(const std::exception&) {
				std::lock_guard lock(mutex);
				std::lock_guard stateLock(entry->mutex);
				if (!entry->retired && !entry->editorRevision) entry->info["checksum"]["status"]="unavailable";
			}
		}
		waitingForFirmware.clear();
	}

	std::shared_ptr<Entry> find(const std::string& id) const {
		std::lock_guard lock(mutex);
		auto it = entries.find(id.empty() ? selected : id);
		return it == entries.end() ? nullptr : it->second;
	}

	static std::pair<std::shared_ptr<Instance>,const char*> active(const std::shared_ptr<Entry>& entry) {
		if (auto instance=entry->get()) {
			std::lock_guard lock(instance->mutex);
			if (!instance->exited) {
				auto state=instance->closing?"closing":instance->latest?"running":"starting";
				return {std::move(instance),state};
			}
		}
		return {nullptr,"off"};
	}

	static std::string state(const std::shared_ptr<Entry>& entry) { return active(entry).second; }

	Json instances(bool includeOnline) {
		std::lock_guard lock(mutex);
		Json items=Json::array();
		for (const auto& [id,entry]:entries) {
			const bool online=entry->folder.empty();
			if (online && !includeOnline) continue;
			const auto [instance,status]=active(entry);
			if (instance) {
				auto info=instance->presentation;
				info.update(Json{{"id",id},{"modelId",online?entry->info.at("modelId"):Json(id)},{"online",online},{"state",status}});
				items.push_back(std::move(info));
			}
		}
		return {{"instances",std::move(items)}};
	}

#ifdef CASIOEMU_SERVER_ONLINE
	// Keep polling independent of provider I/O. Only the serialized online
	// command handler may download or publish a new model.
	std::vector<OnlineModelEntry> onlineModels;
	std::string downloading;
	Json onlineList() {
		std::lock_guard lock(mutex);
		std::map<std::string,Json> active;
		for (auto it=entries.begin();it!=entries.end();) {
			auto entry=it->second;
			if (!entry->folder.empty()) {++it;continue;}
			auto status=state(entry);
			if (status=="off") {
				if (!entry->get()) {++it;continue;}
				it=entries.erase(it);
				continue;
			}
			auto info=entry->info;
			const auto modelId=info.at("modelId").get<std::string>();
			info.erase("modelId");
			info["id"]=modelId;
			info["instanceId"]=it->first;
			info["state"]=status;
			active.emplace(modelId,std::move(info));
			++it;
		}
		Json items=Json::array();
		for (const auto& m:onlineModels) {
			if (auto it=active.find(m.id);it!=active.end()) {
				items.push_back(std::move(it->second));
				active.erase(it);
			} else items.push_back({{"id",m.id},{"name",m.name},{"family",m.model_type},{"real",m.real_hardware},
				{"instanceId",nullptr},{"state",downloading==m.id?"starting":"off"}});
		}
		// A provider may delist a model while its instance is still running.
		for (auto& [id,info]:active) items.push_back(std::move(info));
		return items;
	}

	void clearOnline() {
		std::vector<std::shared_ptr<Instance>> stopping;
		{
			std::lock_guard lock(mutex);
			onlineModels.clear();
			downloading.clear();
			for (auto it=entries.begin();it!=entries.end();) {
				if (!it->second->folder.empty()) {++it;continue;}
				if (auto instance=it->second->get()) stopping.push_back(instance);
				it=entries.erase(it);
			}
		}
		for (auto& instance:stopping) instance->stop();
		const auto deadline=std::chrono::steady_clock::now()+3s;
		for (auto& instance:stopping) {
			std::unique_lock lock(instance->mutex);
			if (!instance->changed.wait_until(lock,deadline,[&]{return instance->exited;}) && instance->cancelProcess)
				instance->cancelProcess();
		}
	}
	void discardUnstarted(const std::string& id) {
		std::lock_guard lock(mutex);
		auto i=entries.find(id);
		if(i!=entries.end() && i->second->folder.empty() && !i->second->get()) entries.erase(i);
	}
	std::string addOnline(const OnlineModelEntry& model, const Bytes& archive) {
		const auto& modelId=model.id;
		auto resources=LoadOnlineModelPackage(archive,modelId);
		ModelInfo m;
		if (!LoadModelInfoFromResourceStore(*resources,m)) throw std::runtime_error("Invalid online model");
		auto entry=std::make_shared<Entry>();
		const auto& face=m.sprites.at("rsd_interface").dest;
		if (face.w<=0 || face.h<=0) throw std::runtime_error("Invalid online panel size");
		entry->info={{"modelId",modelId},{"name",model.name},{"width",face.w},{"height",face.h},
			{"family",model.model_type},{"real",model.real_hardware}};
		entry->onlinePayload=std::string(1,'\0')+modelId+std::string(1,'\0');
		entry->onlinePayload.append(reinterpret_cast<const char*>(archive.data()),archive.size());
		auto panel=resources->Read(m.interface_path);
		entry->renderedPanel.assign(panel.begin(),panel.end());
		entry->panelMime=m.interface_path.ends_with(".svg")?"image/svg+xml":"image/png";
		for (const auto& btn:m.buttons) entry->keys.insert(btn.kiko);
		std::lock_guard lock(mutex);
		std::random_device r;
		std::string id;
		do { id=std::to_string((uint64_t(r())<<32)|r()); } while (entries.contains(id));
		entries.emplace(id,std::move(entry));
		return id;
	}
#endif
	void removeMissing(const fs::path& root, const std::set<std::string>& seen) {
		std::vector<std::pair<std::string,std::shared_ptr<Entry>>> missing;
		{
			std::lock_guard lock(mutex);
			for (const auto& [id,entry]:entries)
				if (entry->folder.parent_path()==root && !seen.contains(id)) missing.emplace_back(id,entry);
		}
		for (const auto& [id,entry]:missing) {
			std::lock_guard operation(entry->operationMutex);
			std::lock_guard lock(mutex);
			const auto it=entries.find(id);
			if (it==entries.end() || it->second!=entry) continue;
			std::lock_guard stateLock(entry->mutex);
			if (entry->current) {
				std::lock_guard instanceLock(entry->current->mutex);
				if (!entry->current->exited) continue;
			}
			entry->retired=true;
			entries.erase(it);
		}
	}
	void stopAll() {
		std::lock_guard lock(mutex);
		for(auto& [id,entry]:entries) if(auto i=entry->get()) i->stop();
	}

	Json list() {
		std::lock_guard lock(mutex);
		Json items = Json::array();
		for (auto& [id, entry] : entries) {
			if (entry->folder.empty()) continue; // Online launches never enter the local library.
			auto info = entry->info;
			const auto [instance,status]=active(entry);
			info["state"]=status;
			info["instanceId"]=instance?Json(id):Json(nullptr);
			info["activePresentation"]=instance?instance->presentation:Json(nullptr);
			items.push_back(std::move(info));
		}
		return {{"models",items},{"selected",selected}};
	}
};
}

int RunWebServer(const std::map<std::string, std::string>& args, const char* executable) try {
	if (args.count("worker")) return Worker(args.at("worker")).run();
	const auto portText = args.count("ws") ? args.at("ws") : "8796";
	int port = 0;
	auto end = portText.data() + portText.size();
	auto result = std::from_chars(portText.data(), end, port);
	if (result.ec != std::errc{} || result.ptr != end || port < 1 || port > 65535)
		throw std::runtime_error("Invalid ws port");
	const auto root = args.count("webroot") ? args.at("webroot") : "frontend/dist";
	auto models = args.count("models") ? fs::path(args.at("models")) : fs::path("models");
	if (!args.count("models") && !fs::exists(models))
		models = fs::absolute(executable).parent_path()/"models";
	Catalog catalog;
	if (fs::is_directory(models)) {
		for (const auto& file : fs::directory_iterator(models)) {
			if (file.is_symlink() || !file.is_directory() || file.path().filename().string().starts_with(".")) continue;
			try { catalog.add(file.path(), false, true); }
			catch (const std::exception& e) { fprintf(stderr, "Skipping model: %s\n", e.what()); }
		}
	}
	if (args.count("model")) catalog.add(args.at("model"), true, true);

	httplib::Server server;
	server.new_task_queue = [] { return new httplib::ThreadPool(8, 128); };
	if (!server.set_mount_point("/", root)) throw std::runtime_error("Cannot mount " + root);
	server.Get("/(emu|debugger)/?", [&](const httplib::Request&, httplib::Response& res) {
		res.set_file_content((fs::path(root)/"index.html").string());
	});
	const auto localHost = "127.0.0.1:"+std::to_string(port);
	const auto localhostAlias = "localhost:"+std::to_string(port);
	auto directHost = [&](const httplib::Request& req) {
		const auto host=req.get_header_value("Host");
		return req.remote_addr=="127.0.0.1" && (host==localHost || host==localhostAlias) &&
			!req.has_header("Forwarded") && !req.has_header("X-Forwarded-Host") &&
			!req.has_header("X-Forwarded-For") && !req.has_header("X-Forwarded-Proto");
	};
	auto directOrigin = [&](const httplib::Request& req) {
		return directHost(req) && req.get_header_value("Origin")=="http://"+req.get_header_value("Host");
	};
	auto localRequest = [&](const httplib::Request& req) {
		const auto host=req.get_header_value("Host");
		const auto origin=req.get_header_value("Origin");
		return !host.empty() && (origin=="http://"+host || origin=="https://"+host)
			&& req.get_header_value("X-CasioEmu-Local-Manager")=="1";
	};
#ifdef CASIOEMU_SERVER_ONLINE
	const auto savedProvider=[] {
		std::ifstream settings{"online_api.cfg"};
		std::string value;
		if (std::getline(settings,value) && value.size()<512) {
			if (!value.empty() && value.back()=='\r') value.pop_back();
			return value;
		}
		return std::string();
	};
	const auto validProvider=[](std::string_view value) {
		const bool secure=value.starts_with("https://");
		if (value.size()>=512 || (!secure && !value.starts_with("http://127.0.0.1:"))
			|| value.find_first_of("?#@ ")!=std::string_view::npos || value.find(char(92))!=std::string_view::npos
			|| std::any_of(value.begin(),value.end(),[](unsigned char c){return c<32 || c==127;})) return false;
		const auto afterScheme=value.substr(secure?8:7);
		const auto authority=afterScheme.substr(0,afterScheme.find('/'));
		if(authority.empty() || authority.front()==':') return false;
		const auto hostEnd=authority.front()=='['?authority.find(']'):authority.find(':');
		if (authority.front()=='[' && (hostEnd==std::string_view::npos || hostEnd<2)) return false;
		const auto portAt=authority.front()=='['?hostEnd+1:hostEnd;
		if (portAt!=std::string_view::npos && portAt<authority.size()) {
			if(authority[portAt]!=':') return false;
			const auto digits=authority.substr(portAt+1);
			unsigned int port{};
			const auto result=std::from_chars(digits.data(),digits.data()+digits.size(),port);
			if (result.ec!=std::errc{} || result.ptr!=digits.data()+digits.size() || port==0 || port>65535) return false;
		}
		return true;
	};

	std::mutex onlineMutex;
	std::unique_ptr<OnlineModelClient> onlineClient;
	std::string onlineToken, onlineState;
	auto loadOnlineModels=[&] {
		auto models=onlineClient->ListModels(onlineToken);
		std::set<std::string> seen;
		std::lock_guard lock(catalog.mutex);
		catalog.onlineModels.clear();
		for (auto& model:models)
			if (seen.insert(model.id).second) catalog.onlineModels.push_back(std::move(model));
	};
	auto provider=savedProvider();
	bool sessionOnly=false;
	auto restoreLogin=[&] {
		if (!validProvider(provider)) return;
		try {
			auto client=std::make_unique<OnlineModelClient>(provider);
			auto token=LoadOnlineToken(client->ApiBase());
			if (!token.empty()) {
				onlineClient=std::move(client);
				onlineToken=std::move(token);
			}
		} catch (const std::exception&) {
			// A missing or inaccessible credential store must not block startup.
		}
	};
	auto forgetLogin=[&] {
		if (onlineClient) ClearOnlineToken(onlineClient->ApiBase());
		catalog.clearOnline();
		onlineToken.clear();
		onlineState.clear();
		onlineClient.reset();
		sessionOnly=false;
	};
	restoreLogin();
	std::chrono::steady_clock::time_point onlineExpiry{};
	auto onlineReply=[](httplib::Response& res,const Json& data) {
		res.set_header("Cache-Control","no-store");
		res.set_content(data.dump(),"application/json");
	};
	{
		server.Get("/api/online/status", [&](const httplib::Request& req, httplib::Response& res) {
			if (!directHost(req)) {res.status=403;return;}
			std::lock_guard lock(onlineMutex);
			onlineReply(res,{{"address",provider},{"signedIn",!onlineToken.empty()},{"sessionOnly",sessionOnly}});
		});
		server.Get("/api/online/models", [&](const httplib::Request& req, httplib::Response& res) {
			if (!directHost(req)) {res.status=403;return;}
			onlineReply(res,{{"models",catalog.onlineList()}});
		});
		server.Post("/api/online/([a-z]+)", [&](const httplib::Request& req, httplib::Response& res) {
			if (!directOrigin(req) || req.get_header_value("X-CasioEmu-Local-Manager")!="1") { res.status=403; return; }
			std::lock_guard lock(onlineMutex);
			try {
				const auto op=req.matches[1].str();
				if (op=="address") {
					if (!onlineToken.empty()) {res.status=409;return;}
					if (!req.body.empty() && !validProvider(req.body)) {res.status=400;return;}
					std::ofstream settings{"online_api.cfg",std::ios::trunc};
					if (!settings) {res.status=500;return;}
					settings<<req.body;
					settings.close();
					if (!settings) {res.status=500;return;}
					onlineState.clear();
					onlineClient.reset();
					provider=req.body;
					restoreLogin();
					res.status=204;
				} else if (op=="login") {
					if (!onlineToken.empty()) {res.status=409;return;}
					if (!validProvider(provider)) {res.status=400;return;}
					onlineClient=std::make_unique<OnlineModelClient>(provider);
					ClearOnlineToken(onlineClient->ApiBase());
					std::random_device r;
					onlineState.clear();
					for (int i=0;i<5;++i) onlineState+=std::to_string(r());
					onlineExpiry=std::chrono::steady_clock::now()+10min;
					auto auth=onlineClient->StartAuthorization("http://"+localHost+"/online-approval/"+onlineState);
					if (!(auth.verification_uri.starts_with("https://") ||
						auth.verification_uri.starts_with("http://127.0.0.1:"))) throw std::runtime_error("Unsafe approval URL");
					onlineReply(res,{{"verificationUrl",auth.verification_uri}});
				} else if (op=="logout") {
					if (onlineClient && !onlineToken.empty()) {
						try { onlineClient->RevokeDevice(onlineToken); }
						catch (const std::exception&) { /* Always finish local logout. */ }
					}
					forgetLogin();
					res.status=204;
				} else if (!onlineClient || onlineToken.empty()) {
					res.status=401;
				} else if (op=="refresh") {
					loadOnlineModels();
					onlineReply(res,{{"models",catalog.onlineList()}});
				} else if (op=="launch") {
					if (req.body.size()>80 || req.body.empty() || req.body.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=std::string::npos) {res.status=400; return;}
					size_t count=0;
					for (const auto& item:catalog.onlineList()) {
						if (item.at("state")=="off") continue;
						if (item.at("id")==req.body) {
							if (item.at("state")=="running") onlineReply(res,item);
							else res.status=409;
							return;
						}
						++count;
					}
					if(count>=4) {res.status=409;return;}
					auto findModel=[&] {
						return std::find_if(catalog.onlineModels.begin(),catalog.onlineModels.end(),
							[&](const auto& m){return m.id==req.body;});
					};
					if (findModel()==catalog.onlineModels.end()) loadOnlineModels();
					auto model=findModel();
					if (model==catalog.onlineModels.end()) {res.status=404;return;}
					struct Download {
						Catalog& catalog;
						~Download() {std::lock_guard lock(catalog.mutex);catalog.downloading.clear();}
					} download{catalog};
					{std::lock_guard lock(catalog.mutex);catalog.downloading=req.body;}
					auto archive=onlineClient->DownloadModel(onlineToken,req.body);
					const auto id=catalog.addOnline(*model,archive);
					std::shared_ptr<Instance> instance;
					auto entry=catalog.find(id);
					try {instance=entry->start(executable,portText+"/worker/"+id+"/");}
					catch (...) {catalog.discardUnstarted(id);throw;}
					if(!instance) {catalog.discardUnstarted(id);res.status=503;return;}
					{
						std::unique_lock lock(instance->mutex);
						instance->changed.wait_for(lock,12s,[&]{return instance->closing||instance->latest;});
						if(instance->closing||!instance->latest) {
							lock.unlock();
							instance->stop();
							if(instance->cancelProcess)instance->cancelProcess();
							res.status=503;return;
						}
					}
					for (const auto& item:catalog.onlineList())
						if (item.at("instanceId")==id && item.at("state")=="running") {onlineReply(res,item);return;}
					res.status=409;
				} else res.status=404;
			} catch(const OnlineAuthenticationError&) { forgetLogin(); res.status=401; }
			catch(const std::exception&) { res.status=502; }
		});
		server.Get("/online-approval/([0-9]+)", [&](const httplib::Request& req, httplib::Response& res){
			if (req.remote_addr!="127.0.0.1" || req.get_header_value("Host")!=localHost || req.has_header("Forwarded") ||
				req.has_header("X-Forwarded-Host") || req.has_header("X-Forwarded-For") || req.has_header("X-Forwarded-Proto")) {res.status=403;return;}
			std::lock_guard lock(onlineMutex);
			if (!onlineClient || onlineState!=req.matches[1].str() || std::chrono::steady_clock::now()>onlineExpiry) {res.status=400;return;}
			onlineState.clear();
			try {
				onlineClient->PollAuthorization(req.get_param_value("approval_grant"),onlineToken);
				sessionOnly=!OnlineTokenPersistenceAvailable();
				if (!sessionOnly) {
					try { SaveOnlineToken(onlineClient->ApiBase(),onlineToken); }
					catch (const std::exception&) { sessionOnly=true; }
				}
				res.set_header("Cache-Control","no-store");
				res.set_redirect("/");
			} catch(const std::exception&) { res.status=401; }
		});
	}
#endif
	// Directory topology (import destinations and rescan), not model saves.
	std::mutex importMutex;
	server.Post("/api/local/refresh", [&](const httplib::Request& req, httplib::Response& res) {
		if (!localRequest(req)) {res.status=403; return;}
		try {
			std::lock_guard lock(importMutex);
			const auto root = fs::canonical(models);
			std::set<std::string> seen;
			for (const auto& file: fs::directory_iterator(root)) {
				if (file.is_symlink() || !file.is_directory() || file.path().filename().string().starts_with(".")) continue;
				try { auto id=catalog.add(file.path(),false,false,true); if (!id.empty()) seen.insert(std::move(id)); }
				catch (const std::exception&) {}
			}
			catalog.removeMissing(root,seen);
			res.status=204;
		} catch (const std::exception&) { res.status=500; }
	});
	server.Post("/api/local/import", [&](const httplib::Request& req, httplib::Response& res) {
		if (!localRequest(req)) { res.status=403; return; }
		if (req.body.empty() || req.body.size()>16*1024*1024) { res.status=413; return; }
		auto fail=[&](int status,const char* code) { res.status=status; res.set_content(Json{{"error",code}}.dump(),"application/json"); };
		try {
			std::istringstream input(req.body,std::ios::binary);
			Binary::BoundInput(input);
			RomPackage package;
			Binary::Read(input,package);
			if (!input || input.rdbuf()->in_avail()!=0 || package.EncryptionVersion>2 || package.RomData.empty() || package.InterfaceData.empty()) {
				fail(400,"invalid-package"); return;
			}
			if (package.IsEncrypted) {
				const auto password=req.get_header_value("X-CasioEmu-Package-Password");
				if (password.empty()) { fail(422,"password-required"); return; }
				if (package.EncryptionVersion==2 &&
				    (package.Salt.size()!=16 || package.Nonce.size()!=12 || package.Hmac.size()!=32)) {
					fail(400,"invalid-package"); return;
				}
				try { package.Decrypt(password); } catch (const std::exception&) { fail(422,"password-invalid"); return; }
			}
			const auto safeRelative=[](const std::string& n) {
				if (n.empty() || n.find_first_of("\\:")!=std::string::npos ||
					n.find(char(0))!=std::string::npos) return false;
				const fs::path path(n);
				if (path.has_root_path()) return false;
				for (const auto& part:path) {
					auto name=part.string();
					std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return char(std::tolower(c));});
					if (name.empty() || name=="." || name==".." || name=="config.bin" || name=="config.json") return false;
				}
				return true;
			};
			const auto& m=package.ModelInfo;
			if (!safeRelative(m.rom_path) || !safeRelative(m.interface_path)
				|| (!m.flash_path.empty() && !safeRelative(m.flash_path))
				|| (!m.board_path.empty() && !safeRelative(m.board_path))) {
				fail(400,"unsupported-assets"); return;
			}
			std::set<std::string> files;
			for (auto n:{m.rom_path,m.interface_path,m.flash_path}) if (!n.empty()) {
				n=fs::path(n).generic_string();
				std::transform(n.begin(),n.end(),n.begin(),[](unsigned char c){return char(std::tolower(c));});
				if (!files.insert(n).second) { fail(400,"unsupported-assets"); return; }
			}
			std::lock_guard lock(importMutex);
			const auto root=fs::canonical(models);
			std::string name=req.get_header_value("X-CasioEmu-Package-Name");
			for (char& c:name) if (!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_')) c='_';
			if (name.size()>80) name.resize(80);
			if (name.empty()) name="model";
			auto dest=root/name;
			for (unsigned i=2;fs::symlink_status(dest).type()!=fs::file_type::not_found;++i) dest=root/(name+"-"+std::to_string(i));
			std::random_device random;
			auto stage=root/(".import-"+std::to_string(random())+"-"+std::to_string(random()));
			if (!fs::create_directory(stage)) throw std::runtime_error("Cannot stage package");
			struct Cleanup {fs::path p; ~Cleanup(){std::error_code e; fs::remove_all(p,e);}} cleanup{stage};
			const auto stagedModel=stage/"model";
			fs::create_directory(stagedModel);
			for (const auto& n:{m.rom_path,m.interface_path,m.flash_path})
				if (!n.empty()) fs::create_directories((stagedModel/n).parent_path());
			// The existing package stores parsed SVG geometry in config.bin.
			package.ExtractTo(stagedModel);
			ModelInfo checked;
			if (!LoadModelInfoFromFolder(stage/"model",checked) || !checked.sprites.count("rsd_interface") ||
				(!checked.sprites.count("rsd_pixel") && checked.hardware_id!=HW_SOLARII)) { fail(400,"invalid-model"); return; }
			if (fs::exists(dest)) { fail(409,"name-collision"); return; }
			fs::rename(stage/"model",dest);
			try { catalog.add(dest,false); }
			catch (...) { std::error_code e; fs::remove_all(dest,e); throw; }
			res.status=201;
		} catch (const std::exception&) { fail(400,"import-failed"); }
	});
	server.Post("/api/local/export/([0-9]+)", [&](const httplib::Request& req, httplib::Response& res) {
		if (!localRequest(req)) { res.status=403; return; }
		auto fail=[&](const char* code) {
			res.status=422;
			res.set_content(Json{{"error",code}}.dump(),"application/json");
		};
		try {
			const auto entry=catalog.find(req.matches[1].str());
			if (!entry || entry->folder.empty()) { res.status=404; return; }
			std::lock_guard operation(entry->operationMutex);
			const auto root=fs::canonical(models);
			if (entry->retired || entry->folder.parent_path()!=root || fs::canonical(entry->folder)!=entry->folder) { res.status=404; return; }
			RomPackage package;
			// Use the same portable path and read rules as desktop export.
			package.Load(entry->folder);
			auto password=req.get_header_value("X-CasioEmu-Package-Password");
			if (!password.empty()) package.Encrypt(password);
			std::ostringstream out(std::ios::binary);
			Binary::Write(out,package);
			res.set_header("Cache-Control","no-store");
			res.set_content(std::move(out).str(),"application/octet-stream");
		} catch (const RomPackageNonPortablePath&) { fail("nonportable-path"); }
		catch (const std::exception&) { fail("export-failed"); }
	});
	auto editorReply=[](httplib::Response& response, const Json& value) {
		response.set_header("Cache-Control","no-store");
		response.set_content(value.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
	};
	server.Get("/api/local/editor/([0-9]{1,20})", [&](const httplib::Request& req, httplib::Response& res) {
		// Same local management channel as import/export. GET browsers need
		// not send Origin; cross-origin requests cannot send this header.
		if (req.get_header_value("X-CasioEmu-Local-Manager")!="1") {res.status=403;return;}
		const auto entry=catalog.find(req.matches[1].str());
		if (!entry || entry->folder.empty()) {res.status=404;return;}
		std::lock_guard operation(entry->operationMutex);
		if (entry->retired) {res.status=404;return;}
		try {
			ModelInfo model;
			std::string error;
			if (!LoadModelInfoFromFolder(entry->folder,model,nullptr,&error,false)) throw std::runtime_error(error);
			editorReply(res,local_editor::Snapshot(entry->folder,model));
		} catch (const std::exception& e) {
			res.status=422;
			editorReply(res,{{"error","load"},{"detail",e.what()}});
		}
	});
	server.Get("/api/local/editor/([0-9]{1,20})/panel", [&](const httplib::Request& req, httplib::Response& res) {
		const auto entry=catalog.find(req.matches[1].str());
		if (!entry || entry->folder.empty()) {res.status=404;return;}
		// Follow native edits on reopen, never a path supplied by the caller.
		fs::path panel;
		{
			std::lock_guard operation(entry->operationMutex);
			ModelInfo model;
			if (entry->retired || !LoadModelInfoFromFolder(entry->folder,model,nullptr,nullptr,false)) {res.status=404;return;}
			panel=entry->folder/model.interface_path;
		}
		localPanel(panel,res);
	});
	server.Put("/api/local/editor/([0-9]{1,20})", [&](const httplib::Request& req, httplib::Response& res) {
		if (!localRequest(req)) {res.status=403;return;}
		if (req.body.empty() || req.body.size()>4*1024*1024) {res.status=413;return;}
		const auto entry=catalog.find(req.matches[1].str());
		if (!entry || entry->folder.empty()) {res.status=404;return;}
		std::lock_guard operation(entry->operationMutex);
		if (entry->retired) {res.status=404;return;}
		if (const auto instance=entry->get()) {
			std::lock_guard stateLock(instance->mutex);
			if (!instance->exited && !instance->latest) {
				res.status=409;
				editorReply(res,{{"error","starting"}});
				return;
			}
		}
		try {
			const auto change=Json::parse(req.body);
			ModelInfo before;
			std::string error;
			if (!LoadModelInfoFromFolder(entry->folder,before,nullptr,&error,false)) throw std::runtime_error(error);
			if (change.at("revision")!=local_editor::Revision(entry->folder,before)) {
				res.status=409;
				editorReply(res,{{"error","stale"}});
				return;
			}
			auto update=local_editor::Apply(entry->folder,before,change);
			auto info=inspectFirmware(entry->folder,update);
			SaveEditedModelInfo(entry->folder,before,update,validateEditedResources);
			const auto& face=update.sprites.at("rsd_interface");
			info.update(Json{{"name",update.model_name},{"width",face.dest.w},{"height",face.dest.h},
				{"source",rect(face.src)},{"hardware",update.hardware_id},{"real",update.real_hardware},
				{"panelRevision",newPresentationRevision()}});
			auto image=entry->folder/update.interface_path;
			std::set<int> keys;
			for (const auto& button:update.buttons) keys.insert(button.kiko);
			{
				// Keep saved metadata and path/key snapshot in sync. Retirement
				// takes the same operation lock and cannot replace this entry.
				std::lock_guard catalogLock(catalog.mutex);
				std::lock_guard stateLock(entry->mutex);
				entry->info.update(info);
				entry->image=std::move(image);
				entry->keys=std::move(keys);
				++entry->editorRevision;
			}
			editorReply(res,local_editor::Snapshot(entry->folder,update));
		} catch (const local_editor::Invalid& e) {
			res.status=422;
			editorReply(res,{{"error",e.what()},{"field",e.field}});
		} catch (const Json::exception&) {
			res.status=400;
			editorReply(res,{{"error","invalid"}});
		} catch (const std::exception& e) {
			res.status=422;
			editorReply(res,{{"error","save"},{"detail",e.what()}});
		}
	});
#ifdef CASIOEMU_SERVER_ONLINE
	UpdateChecker updateChecker;
	server.Get("/api/startup/update", [&](const httplib::Request&, httplib::Response& res) {
		res.set_header("Cache-Control","no-store");
		updateChecker.Start();
		if(!updateChecker.Ready()) {res.status=202;return;}
		const auto result=updateChecker.TakeResult(false);
		if(result.tag.empty()) {res.status=204;return;}
		res.set_content(Json{{"tag",result.tag},{"url",result.url},{"title",result.title},{"notes",result.notes}}
			.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
	});
#endif
	server.Get("/api/startup", [&](const httplib::Request&, httplib::Response& res) {
		res.set_header("Cache-Control", "no-store");
		res.set_content(Json{{"notice",startup_copyright_warn},{"licenses",licenses_str},
			{"tag",GIT_LATEST_TAG},{"commit",GIT_COMMIT_HASH}}.dump(-1,' ',false,Json::error_handler_t::replace),
			"application/json");
	});
	server.Get("/api/local/models", [&](const httplib::Request& req, httplib::Response& res) {
		res.set_header("Cache-Control","no-store");
		auto listing = catalog.list();
		#ifdef CASIOEMU_SERVER_ONLINE
		listing["onlineModels"] = directHost(req);
#endif
		res.set_content(listing.dump(-1, ' ', false, Json::error_handler_t::replace), "application/json");
	});
	auto start = [&](const std::string& id) {
		auto entry = catalog.find(id);
		return entry ? entry->start(executable, portText + "/worker/" + id + "/") : nullptr;
	};
	server.Get("/api/instances", [&](const httplib::Request& req, httplib::Response& res) {
		res.set_header("Cache-Control","no-store");
		res.set_content(catalog.instances(directHost(req)).dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
	});
	server.Post("/api/local/launch", [&](const httplib::Request& req, httplib::Response& res) {
		if (req.body.empty() || req.body.size()>20 || req.body.find_first_not_of("0123456789")!=std::string::npos) {res.status=400;return;}
		auto model=catalog.find(req.body);
		if (!model || model->folder.empty()) {res.status=404;return;}
		auto instance=model->start(executable,portText+"/worker/"+req.body+"/");
		if (!instance) { res.status = 404; return; }
		std::unique_lock lock(instance->mutex);
		instance->changed.wait_for(lock, 12s, [&] { return instance->closing || instance->latest; });
		res.status = instance->closing || !instance->latest ? 503 : 204;
	});
	server.Delete("/api/instances/([0-9]+)", [&](const httplib::Request& req, httplib::Response& res) {
		auto entry = catalog.find(req.matches[1].str());
		if (!entry) { res.status = 404; return; }
		if (entry->folder.empty() && !directOrigin(req)) {res.status=403;return;}
		if (auto instance = entry->get()) {
			instance->stop();
			std::unique_lock lock(instance->mutex);
			if(!instance->changed.wait_for(lock, 3s, [&] { return instance->exited; }) && entry->folder.empty()) {
				if(instance->cancelProcess)instance->cancelProcess();
				res.status=202;return;
			}
		}
		res.status = 204;
	});
	server.Get("/api/local/models/([0-9]+)/panel", [&](const httplib::Request& req, httplib::Response& res) {
		const auto entry=catalog.find(req.matches[1].str());
		if (!entry || entry->folder.empty()) {res.status=404;return;}
		fs::path panel;
		{
			std::lock_guard lock(entry->mutex);
			panel=entry->image;
		}
		localPanel(panel,res);
	});
	server.Get("/api/instances/([0-9]+)/panel", [&](const httplib::Request& req, httplib::Response& res) {
		auto entry = catalog.find(req.matches[1].str());
		if (!entry) { res.status = 404; return; }
		res.set_header("Cache-Control","no-store");
		#ifdef CASIOEMU_SERVER_ONLINE
		if (entry->folder.empty()) { if(!directHost(req)){res.status=403;return;} res.set_header("Content-Security-Policy","sandbox; default-src 'none'; style-src 'unsafe-inline'; img-src data:"); res.set_header("X-Content-Type-Options","nosniff"); res.set_content(entry->renderedPanel,entry->panelMime); return; }
#endif
		fs::path panel;
		{
			std::lock_guard entryLock(entry->mutex);
			panel=entry->image;
			if (const auto& instance=entry->current) {
				std::lock_guard stateLock(instance->mutex);
				if (!instance->exited) panel=instance->panel;
			}
		}
		localPanel(panel,res);
	});
	server.WebSocket("/worker/([0-9]+)/([0-9]+)", [&](const httplib::Request& req, Socket& ws) {
		if (auto entry = catalog.find(req.matches[1].str()))
			if (auto instance = entry->get()) {
#ifdef CASIOEMU_SERVER_ONLINE
				if (entry->folder.empty()) { instance->attach(ws,req.matches[2].str(),entry->onlinePayload); return; }
#endif
				instance->attach(ws, req.matches[2].str(), entry->folder.string());
			}
	});
	server.WebSocket("/ws", [&](const httplib::Request& req, Socket& ws) {
		if (auto entry = catalog.find(req.get_param_value("id")))
			if (!entry->folder.empty() || directOrigin(req))
				if (auto instance = entry->get()) instance->client(ws);
	});
	server.set_tcp_nodelay(true);
	if (!server.bind_to_port("127.0.0.1", port)) throw std::runtime_error("Cannot bind local port");
	std::signal(SIGINT, stopServer);
	std::signal(SIGTERM, stopServer);
	std::thread network([&] {
		server.listen_after_bind();
		stopping = true;
	});
	std::jthread firmware([&](std::stop_token stop){catalog.inspectWaiting(stop);});
	printf("CasioEmu http://127.0.0.1:%d/ (%zu models)\n", port, catalog.list()["models"].size());
	fflush(stdout);
	if (!catalog.selected.empty()) start(catalog.selected);
	while (!stopping) casioemu::platform::SleepMs(100);
	catalog.stopAll();
	server.stop();
	network.join();
	return 0;
} catch (const std::exception& error) {
	fprintf(stderr, "Headless startup failed: %s\n", error.what());
	return 1;
}
