#pragma once
#include "ModelConfig.h"
#include "ModelImportLimits.hpp"
#include <string_view>
#include "../../third_party/nlohmann/json.hpp"
#include <filesystem>
#include <functional>
#include <stdexcept>

namespace casioemu::library {
namespace fs = std::filesystem;
using Json = nlohmann::json;

// Stable application failures. The HTTP adapter assigns status codes.
enum class Failure { invalid, missing, conflict, rejected, unauthorized, unavailable, upstream, internal };
struct ServiceError : std::runtime_error {
	Failure kind;
	std::string field, detail;
	ServiceError(Failure kind, const std::string& code, std::string field={}, std::string detail={})
		: std::runtime_error(code), kind(kind), field(std::move(field)), detail(std::move(detail)) {}
};

void copyModel(const fs::path& source,const fs::path& dest,const Json& options);
void cloneModel(const fs::path& source,const Json& options,const std::function<void(const fs::path&)>& publish);
Json pendingFirmware(const ModelInfo& model);
Json inspectFirmware(const fs::path& folder, const ModelInfo& model);
Json readEditor(const fs::path& folder);
ModelInfo saveEditor(const fs::path& folder, const Json& change);
Json editorSnapshot(const fs::path& folder, const ModelInfo& model);
std::string exportPackage(const fs::path& folder, const std::string& password);
// Raw file imports in every host use the same manifest and resource checks.
struct ImportManifest {
	std::string folder;
	std::vector<std::pair<std::string,std::size_t>> files;
};
ImportManifest parseImportManifest(std::string_view text);
void validateStagedImport(const fs::path& folder, const ImportManifest& manifest);
void importFiles(const fs::path& root,const std::string& bytes,const std::function<void(const fs::path&)>& publish);
void importPackage(const fs::path& root, const std::string& bytes, std::string name,
	const std::string& password, const std::function<void(const fs::path&)>& publish);
}
