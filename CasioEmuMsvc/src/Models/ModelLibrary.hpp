#pragma once
#include "ModelConfig.h"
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

Json pendingFirmware(const ModelInfo& model);
Json inspectFirmware(const fs::path& folder, const ModelInfo& model);
Json readEditor(const fs::path& folder);
ModelInfo saveEditor(const fs::path& folder, const Json& change);
Json editorSnapshot(const fs::path& folder, const ModelInfo& model);
std::string exportPackage(const fs::path& folder, const std::string& password);
void importFiles(const fs::path& root,const std::string& bytes,const std::function<void(const fs::path&)>& publish);
void importPackage(const fs::path& root, const std::string& bytes, std::string name,
	const std::string& password, const std::function<void(const fs::path&)>& publish);
}
