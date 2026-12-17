#pragma once

#include "ModelInfo.h"
#include "ModelResourceStore.h"

#include <filesystem>
#include <iosfwd>
#include <string>

namespace casioemu {
	constexpr const char* MODEL_CONFIG_JSON = "config.json";
	constexpr const char* MODEL_CONFIG_BIN = "config.bin";

	void WriteModelInfoJson(std::ostream& os, const ModelInfo& model);
	void ReadModelInfoJson(std::istream& is, ModelInfo& model);
	bool LoadModelInfoFromFolder(
		const std::filesystem::path& model_path,
		ModelInfo& model,
		std::string* loaded_from = nullptr,
		std::string* error = nullptr,
		bool update_cache = true);
	bool LoadModelInfoFromResourceStore(
		const ModelResourceStore& resources,
		ModelInfo& model,
		std::string* error = nullptr);
	// Commit only the edited model fields, preserving the rest of an existing source config.
	// The candidate is replaced by the model the native loader will actually see.
	using EditedModelCheck = void (*)(const std::filesystem::path&, const ModelInfo&);
	void SaveEditedModelInfo(const std::filesystem::path& model_path, const ModelInfo& before, ModelInfo& candidate,
		EditedModelCheck check = nullptr);
	void SaveModelInfoJson(const std::filesystem::path& model_path, const ModelInfo& model);
}
