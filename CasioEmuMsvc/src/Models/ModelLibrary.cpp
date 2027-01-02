#define NOMINMAX
#include "ModelLibrary.hpp"
#include "ModelResourceStore.h"
#include "LocalModelEditor.hpp"
#include "Binary.h"
#include <array>
#include "API/NativeSession.hpp"
#include "Chipset/ModelFirmware.hpp"
#include "Peripheral/EpsScreen.hpp"
#include "Ext/Romu.h"
#include "Ext/RomPackage.h"
#include <sstream>
#include <random>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#endif

namespace casioemu::library {
static void validateEditedResources(const fs::path& folder, const ModelInfo& m) {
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
	resourceSize(m.interface_path,"interfacePath");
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

// Computed once per catalogue entry, never on the status poll.
static std::vector<std::string> romNames(const std::string& version) {
	// The database stores six-byte firmware IDs padded to eight bytes.
	// Read records individually because several models can share one ID.
	static const auto names = [] {
		static constexpr unsigned char data[] = {
#include "RomDatabase.inc"
		};
		std::istringstream stream(std::string(reinterpret_cast<const char*>(data), sizeof(data)));
		std::map<std::string, std::vector<std::string>> result;
		uint64_t count{};
		Binary::Read(stream, count);
		for (uint64_t i = 0; i < count; ++i) {
			std::array<char, 8> id{};
			std::string name;
			Binary::Read(stream, id);
			Binary::Read(stream, name);
			name.erase(name.find_last_not_of(' ') + 1);
			auto& aliases = result[std::string(id.data(), 6)];
			if (!name.empty() && std::find(aliases.begin(), aliases.end(), name) == aliases.end())
				aliases.push_back(name);
		}
		return result;
	}();
	auto it = names.find(version.substr(0, 6));
	if (it == names.end()) return {};
	return it->second;
}

// Group ROM variants under their hardware ID, with unidentified ES(P) last.
static constexpr int familyOrder(unsigned short hardwareId, int variant = 3) {
	return hardwareId * 4 + variant;
}

Json pendingFirmware(const ModelInfo& m) {
	const auto* descriptor = FindHardwareDescriptor(m.hardware_id);
	return {{"family",descriptor ? descriptor->display_name : std::to_string(m.hardware_id)},
		{"familyOrder",familyOrder(m.hardware_id)},{"version",nullptr},{"romNames",Json::array()},
		{"checksum",{{"status","unchecked"},{"actual",nullptr},{"expected",nullptr}}}};
}

Json inspectFirmware(const fs::path& folder, const ModelInfo& m) {
	auto result = pendingFirmware(m);
	auto& sum = result["checksum"];
	sum["status"] = "unavailable";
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
	if (m.hardware_id == HW_ES_PLUS && ri.ok) {
		switch (ri.type) {
		case RomInfo::ES: result["family"] = "ES"; result["familyOrder"] = familyOrder(m.hardware_id, 0); break;
		case RomInfo::ESP: result["family"] = "ESP"; result["familyOrder"] = familyOrder(m.hardware_id, 1); break;
		case RomInfo::ESP2nd: result["family"] = "ESP2nd"; result["familyOrder"] = familyOrder(m.hardware_id, 2); break;
		default: break;
		}
	}
	if (ri.ok) {
		std::string version(ri.ver, std::find(ri.ver,ri.ver+8,'\0'));
		if (!version.empty() && std::all_of(version.begin(),version.end(),[](unsigned char c){return c>=32 && c<127;})) {
			result["version"] = version;
			result["romNames"] = romNames(version);
		}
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

static ModelInfo readConfig(const fs::path& folder) {
	ModelInfo model;
	std::string error;
	if (!LoadModelInfoFromFolder(folder,model,nullptr,&error,false))
		throw ServiceError(Failure::rejected,"load",{},error);
	return model;
}

Json editorSnapshot(const fs::path& folder, const ModelInfo& model) {
	return local_editor::Snapshot(folder,model);
}

Json readEditor(const fs::path& folder) {
	return editorSnapshot(folder,readConfig(folder));
}

ModelInfo saveEditor(const fs::path& folder, const Json& change) try {
	// Explicit reload reads the current source, including edits made since the editor opened.
	if (change.value("reloadJson",false)) {
		try { return ReloadModelJson(folder,validateEditedResources); }
		catch (const local_editor::Invalid&) { throw; }
		catch (const std::exception& e) { throw ServiceError(Failure::rejected,"reload-json",{},e.what()); }
	}
	const auto before=readConfig(folder);
	if (change.at("revision")!=local_editor::Revision(folder,before))
		throw ServiceError(Failure::conflict,"stale");
	auto update=local_editor::Apply(folder,before,change);
	SaveEditedModelInfo(folder,before,update,validateEditedResources);
	return update;
} catch (const ServiceError&) { throw; }
catch (const local_editor::Invalid& e) { throw ServiceError(Failure::rejected,e.what(),e.field); }
catch (const Json::exception&) { throw ServiceError(Failure::invalid,"invalid"); }
catch (const std::exception& e) { throw ServiceError(Failure::rejected,"save",{},e.what()); }

static bool safeRelative(const std::string& n,bool asset=true) {
	if (n.empty() || n.find_first_of("\\:")!=std::string::npos ||
		n.find(char(0))!=std::string::npos) return false;
	const fs::path path(n);
	if (path.has_root_path()) return false;
	for (const auto& part:path) {
		auto name=part.string();
		std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return char(std::tolower(c));});
		if (name.empty() || name.back()=='.' || name.back()==' ' || (asset && (name=="config.bin" || name=="config.json"))) return false;
	}
	return true;
}

static ServiceError unavailableModelStorage() {
	return ServiceError(Failure::unavailable,"model-storage-unavailable");
}

// A directory removed during runtime can be recreated by a valid import.
// Reach this only after preliminary content/password validation.
static fs::path prepareImportRoot(const fs::path& configured) {
	if (configured.empty()) throw unavailableModelStorage();
	std::error_code error;
	const auto status=fs::status(configured,error);
	if (!fs::is_directory(status)) {
		if (status.type()!=fs::file_type::not_found ||
			(error && error!=std::errc::no_such_file_or_directory))
			throw unavailableModelStorage();
		error.clear();
		fs::create_directories(configured,error);
	}
	if (error) throw unavailableModelStorage();
	auto root=fs::canonical(configured,error);
	if (error || !fs::is_directory(root,error)) throw unavailableModelStorage();
	return root;
}

static bool occupiedImportPath(const fs::path& path) {
	std::error_code error;
	const auto status=fs::symlink_status(path,error);
	if (status.type()==fs::file_type::not_found &&
		(!error || error==std::errc::no_such_file_or_directory)) return false;
	if (error) throw unavailableModelStorage();
	return true;
}

static void publishImport(const fs::path& configuredRoot,std::string name,
	const std::function<void(const fs::path&)>& write,const std::function<void(const fs::path&)>& publish,
	bool exactName=false) {
	const auto root=prepareImportRoot(configuredRoot);
	if (!exactName) {
		for (char& c:name) if (!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_')) c='_';
		if (name.size()>80) name.resize(80);
		if (name.empty()) name="model";
	}
	auto dest=root/fs::u8path(name);
	if (exactName && occupiedImportPath(dest))
		throw ServiceError(Failure::conflict,"name-collision");
	for (unsigned i=2;!exactName && occupiedImportPath(dest);++i) dest=root/(name+"-"+std::to_string(i));
	std::random_device random;
	auto stage=root/(".import-"+std::to_string(random())+"-"+std::to_string(random()));
	std::error_code error;
	if (!fs::create_directory(stage,error)) throw unavailableModelStorage();
	struct Cleanup {fs::path p; ~Cleanup(){std::error_code e; fs::remove_all(p,e);}} cleanup{stage};
	const auto stagedModel=stage/"model";
	if (!fs::create_directory(stagedModel,error)) throw unavailableModelStorage();
	write(stagedModel);
	ModelInfo checked;
	if (!LoadModelInfoFromFolder(stage/"model",checked) || !checked.sprites.count("rsd_interface") ||
		(!checked.sprites.count("rsd_pixel") && checked.hardware_id!=HW_SOLARII)) { throw ServiceError(Failure::invalid,"invalid-model"); }
	if (occupiedImportPath(dest)) throw ServiceError(Failure::conflict,"name-collision");
	fs::rename(stagedModel,dest,error);
	if (error) {
		if (occupiedImportPath(dest)) throw ServiceError(Failure::conflict,"name-collision");
		throw unavailableModelStorage();
	}
	try { publish(dest); }
	catch (...) { std::error_code e; fs::remove_all(dest,e); throw; }
}

static std::string cloneFolder(const Json& options) {
	const auto name=options.at("folder").get<std::string>();
	if (name.empty() || name.front()=='.' || name.back()=='.' || name.back()==' ' ||
		name.find_first_of("\\/:*?\"<>|")!=std::string::npos ||
		std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32;}))
		throw ServiceError(Failure::invalid,"folder");
	auto base=name.substr(0,name.find('.'));
	std::transform(base.begin(),base.end(),base.begin(),[](unsigned char c){return char(std::tolower(c));});
	if (base=="con" || base=="nul" || base=="aux" || base=="prn" ||
		(base.size()==4 && (base.starts_with("com") || base.starts_with("lpt")) && std::isdigit(base.back())))
		throw ServiceError(Failure::invalid,"folder");
	return name;
}

static bool linked(const fs::path& path) {
#ifdef _WIN32
	const auto attributes=GetFileAttributesW(path.c_str());
	if (attributes==INVALID_FILE_ATTRIBUTES) throw ServiceError(Failure::rejected,"clone");
	return (attributes & FILE_ATTRIBUTE_REPARSE_POINT)!=0;
#else
	return fs::is_symlink(path);
#endif
}

// The destination is a fresh staging folder or a private IDBFS mount.
void copyModel(const fs::path& source,const fs::path& dest,const Json& options) {
	cloneFolder(options);
	const auto name=options.at("name").get<std::string>();
	const auto saves=options.at("saves").get<bool>();
	if (name.find_first_not_of(" \t\r\n")==std::string::npos || name.find('\0')!=std::string::npos ||
		linked(source) || !fs::is_empty(dest)) throw ServiceError(Failure::invalid,"invalid-model");
	// Defer save files until the independent copy's config can be read.
	// A JSON-only model may need its board SVG even to read the config.
	std::vector<fs::path> deferred;
	for (fs::recursive_directory_iterator it(source),end;it!=end;++it) {
		const auto& path=it->path();
		const auto relative=path.lexically_relative(source);
		const auto bytes=path.filename().u8string();
		std::string file(bytes.begin(),bytes.end());
		std::transform(file.begin(),file.end(),file.begin(),[](unsigned char c){return char(std::tolower(c));});
		const bool root=!relative.has_parent_path();
		if (linked(path) || file.starts_with(".model-edit-") || file.starts_with(".casioemu-snapshot-") ||
			file.ends_with(".tmp") || file.ends_with(".bak") || file.ends_with("~") ||
			(root && (file==".folder" || file==".casioemu-session.lock"))) {
			it.disable_recursion_pending();
			continue;
		}
		if (it->is_directory()) fs::create_directory(dest/relative);
		else if (it->is_regular_file()) {
			if (root && !saves && (file=="ram.dmp" || file=="pram.dmp" || file=="flash.dmp" ||
				file.ends_with(".snapshot"))) {
				deferred.push_back(relative);
				continue;
			}
			fs::copy_file(path,dest/relative);
		}
	}
	std::set<fs::path> resources;
	auto addResource=[&](const std::string& file){
		if (file.empty()) return;
		auto relative=fs::path(file).generic_string();
		if (!safeRelative(relative)) throw ServiceError(Failure::invalid,"invalid-model");
		resources.insert(fs::path(relative));
	};
	// A JSON-only board is opened while decoding the configuration. Reject
	// external references before the loader can access them.
	Json json;
	if (fs::exists(dest/"config.json")) {
		json=Json::parse(std::ifstream(dest/"config.json"),nullptr,false);
		for (const auto field:{"interface_path","rom_path","flash_path","board_path"}) {
			const auto value=json.find(field);
			if (value!=json.end() && value->is_string()) addResource(value->get<std::string>());
		}
	}
	auto model=readConfig(dest);
	for (const auto& file:{model.interface_path,model.rom_path,model.flash_path,model.board_path})
		addResource(file);
	for (const auto& file:deferred) {
		// Some 5800P models use flash.dmp as the required flash image.
		if (resources.contains(file)) fs::copy_file(source/file,dest/file);
	}
	// Keep the cache authoritative even if the JSON source has diverged.
	if (model.model_name!=name) {
		model.model_name=name;
		std::ofstream bin(dest/"config.bin",std::ios::binary);
		bin.exceptions(std::ios::badbit|std::ios::failbit);
		model.Write(bin);
		bin.close();
		if (fs::exists(dest/"config.json")) {
			if (!json.is_object()) throw ServiceError(Failure::invalid,"invalid-model");
			json["model_name"]=name;
			std::ofstream out(dest/"config.json",std::ios::binary);
			out.exceptions(std::ios::badbit|std::ios::failbit);
			out<<json.dump(2)<<'\n';
			out.close();
		}
	}
}

void cloneModel(const fs::path& source,const Json& options,const std::function<void(const fs::path&)>& publish) {
	publishImport(source.parent_path(),cloneFolder(options),[&](const fs::path& dest){
		copyModel(source,dest,options);
	},publish,true);
}

ImportManifest parseImportManifest(std::string_view text) try {
	if (text.size()>maxImportManifestBytes) throw ServiceError(Failure::invalid,"invalid-model");
	const auto manifest=Json::parse(text);
	const auto& files=manifest.at("files");
	if (!files.is_array() || files.size()>maxImportFiles) throw ServiceError(Failure::invalid,"invalid-model");
	ImportManifest result{manifest.at("folder").get<std::string>(),{}};
	std::set<fs::path> paths;
	std::size_t total=text.size()+1;
	for (const auto& file:files) {
		if (!file.is_array() || file.size()!=2 || !file.at(1).is_number_integer() || file.at(1)<0)
			throw ServiceError(Failure::invalid,"invalid-model");
		auto name=file.at(0).get<std::string>();
		const auto size=file.at(1).get<std::uint64_t>();
		if (!safeRelative(name,false) || size>maxImportBytes-total ||
			!paths.insert(fs::path(name).lexically_normal()).second)
			throw ServiceError(Failure::invalid,"invalid-model");
		total+=static_cast<std::size_t>(size);
		result.files.emplace_back(std::move(name),static_cast<std::size_t>(size));
	}
	return result;
} catch (const ServiceError&) { throw; }
catch (const std::exception&) { throw ServiceError(Failure::invalid,"invalid-model"); }

static ModelInfo validateImportResources(const ModelResourceStore& resources) {
	ModelInfo model{};
	const bool json=resources.Exists("config.json");
	auto check=[&](const ModelInfo& m) {
		for (const auto& file:{m.rom_path,m.interface_path,m.flash_path,m.board_path}) {
			if (file.empty()) continue;
			if (!safeRelative(file) || (file!=m.board_path && !resources.Exists(file)))
				throw ServiceError(Failure::invalid,"unsupported-assets");
		}
	};
	if (json) {
		if (!LoadModelInfoFromResourceStore(resources,model,nullptr)) throw ServiceError(Failure::invalid,"invalid-model");
		check(model);
	}
	if (!json || resources.Exists("config.bin")) {
		const auto bin=resources.Read("config.bin");
		std::istringstream input(std::string(bin.begin(),bin.end()),std::ios::binary);
		Binary::BoundInput(input);
		ModelInfo binary{};
		binary.Read(input);
		if (!input || input.rdbuf()->in_avail()!=0) throw ServiceError(Failure::invalid,"invalid-model");
		check(binary);
		model=std::move(binary);
	}
	return model;
}

// WASM already has an isolated staged filesystem. Check the same resources
// there without building another buffer containing the entire ROM/flash tree.
class StagedImportResources final : public ModelResourceStore {
	const fs::path folder;
	std::map<std::string,std::size_t> files;
public:
	StagedImportResources(const fs::path& root,const ImportManifest& manifest):folder(root) {
		for (const auto& [name,size]:manifest.files) {
			const auto path=folder/name;
			if (!fs::is_regular_file(path) || fs::file_size(path)!=size)
				throw ServiceError(Failure::invalid,"invalid-model");
			files.emplace(name,size);
		}
	}
	bool Exists(std::string_view name) const override { return files.contains(std::string(name)); }
	std::vector<std::uint8_t> Read(std::string_view name) const override {
		const auto it=files.find(std::string(name));
		if (it==files.end()) throw ServiceError(Failure::invalid,"invalid-model");
		std::vector<std::uint8_t> data(it->second);
		std::ifstream in(folder/it->first,std::ios::binary);
		if (!in || (!data.empty() && !in.read(reinterpret_cast<char*>(data.data()),data.size())))
			throw ServiceError(Failure::invalid,"invalid-model");
		return data;
	}
	void WriteSession(std::string_view,const std::vector<std::uint8_t>&) override {
		throw ServiceError(Failure::invalid,"invalid-model");
	}
};

void validateStagedImport(const fs::path& folder,const ImportManifest& manifest) try {
	validateImportResources(StagedImportResources(folder,manifest));
} catch (const ServiceError&) { throw; }
catch (const std::exception&) { throw ServiceError(Failure::invalid,"invalid-model"); }

// One UTF-8 JSON manifest line followed by the unmodified file bodies.
// Validate the configuration before publishing the entire selected tree.
void importFiles(const fs::path& root,const std::string& bytes,
	const std::function<void(const fs::path&)>& publish) try {
	const auto header=bytes.find('\n');
	if (header>maxImportManifestBytes || bytes.size()>maxImportBytes)
		throw ServiceError(Failure::invalid,"invalid-model");
	const auto manifest=parseImportManifest(std::string_view(bytes).substr(0,header));
	size_t offset=header+1;
	std::map<std::string,std::vector<uint8_t>> data;
	for (const auto& [name,size]:manifest.files) {
		if (size>bytes.size()-offset) throw ServiceError(Failure::invalid,"invalid-model");
		data.try_emplace(name,bytes.begin()+offset,bytes.begin()+offset+size);
		offset+=size;
	}
	if (offset!=bytes.size()) throw ServiceError(Failure::invalid,"invalid-model");
	MemoryModelResourceStore resources(std::move(data));
	const auto model=validateImportResources(resources);
	publishImport(root,manifest.folder.empty()?model.model_name:manifest.folder,[&](const fs::path& folder){
		for (const auto& [file,size]:manifest.files) {
			const auto content=resources.Read(file);
			const auto target=folder/file;
			fs::create_directories(target.parent_path());
			if (fs::exists(target)) throw ServiceError(Failure::invalid,"unsupported-assets");
			std::ofstream out(target,std::ios::binary);
			out.write(reinterpret_cast<const char*>(content.data()),content.size());
			out.close();
			if (!out) throw ServiceError(Failure::invalid,"import-failed");
		}
	},publish);
} catch (const ServiceError&) { throw; }
catch (const std::exception&) { throw ServiceError(Failure::invalid,"invalid-model"); }

void importPackage(const fs::path& root, const std::string& bytes, std::string name,
		const std::string& password, const std::function<void(const fs::path&)>& publish) try {
	std::istringstream input(bytes,std::ios::binary);
	Binary::BoundInput(input);
	RomPackage package;
	Binary::Read(input,package);
	if (!input || input.rdbuf()->in_avail()!=0 || package.EncryptionVersion>2 || package.RomData.empty() || package.InterfaceData.empty()) {
		throw ServiceError(Failure::invalid,"invalid-package");
	}
	if (package.IsEncrypted) {
		if (password.empty()) { throw ServiceError(Failure::rejected,"password-required"); }
		if (package.EncryptionVersion==2 &&
		    (package.Salt.size()!=16 || package.Nonce.size()!=12 || package.Hmac.size()!=32)) {
			throw ServiceError(Failure::invalid,"invalid-package");
		}
		try { package.Decrypt(password); } catch (const std::exception&) { throw ServiceError(Failure::rejected,"password-invalid"); }
	}
	const auto& m=package.ModelInfo;
	if (!safeRelative(m.rom_path) || !safeRelative(m.interface_path)
		|| (!m.flash_path.empty() && !safeRelative(m.flash_path))
		|| (!m.board_path.empty() && !safeRelative(m.board_path))) {
		throw ServiceError(Failure::invalid,"unsupported-assets");
	}
	std::set<std::string> files;
	for (auto n:{m.rom_path,m.interface_path,m.flash_path}) if (!n.empty()) {
		n=fs::path(n).generic_string();
		std::transform(n.begin(),n.end(),n.begin(),[](unsigned char c){return char(std::tolower(c));});
		if (!files.insert(n).second) { throw ServiceError(Failure::invalid,"unsupported-assets"); }
	}
	publishImport(root,name,[&](const fs::path& stagedModel){
		for (const auto& n:{m.rom_path,m.interface_path,m.flash_path})
			if (!n.empty()) fs::create_directories((stagedModel/n).parent_path());
		// The existing package stores parsed SVG geometry in config.bin.
		package.ExtractTo(stagedModel);
	},publish);
} catch (const ServiceError&) { throw; }
catch (const std::exception&) { throw ServiceError(Failure::invalid,"import-failed"); }

std::string exportPackage(const fs::path& folder, const std::string& password) try {
	RomPackage package;
	// Use the same portable path and read rules as desktop export.
	package.Load(folder);
	if (!password.empty()) package.Encrypt(password);
	std::ostringstream out(std::ios::binary);
	Binary::Write(out,package);
	return std::move(out).str();
} catch (const RomPackageNonPortablePath&) { throw ServiceError(Failure::rejected,"nonportable-path"); }
catch (const std::exception&) { throw ServiceError(Failure::rejected,"export-failed"); }
}
