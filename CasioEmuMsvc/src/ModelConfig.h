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
	// Diagnostics retain the original reason without including a private
	// absolute asset path or raw JSON input. The original API error is unchanged.
	std::string ModelErrorForLog(const std::exception& error);
	bool LoadModelInfoFromFolder(
		const std::filesystem::path& model_path,
		ModelInfo& model,
		std::string* loaded_from = nullptr,
		std::string* error = nullptr,
		bool update_cache = true);
	bool LoadModelInfoFromFolder(const std::filesystem::path& model_path,ModelInfo& model,
		std::string* loaded_from,std::string* error,bool update_cache,std::string* diagnostic);
	bool LoadModelInfoFromResourceStore(
		const ModelResourceStore& resources,
		ModelInfo& model,
		std::string* error = nullptr);
	bool LoadModelInfoFromResourceStore(const ModelResourceStore& resources,ModelInfo& model,
		std::string* error,std::string* diagnostic);
	// Commit only the edited model fields, preserving the rest of an existing source config.
	// The candidate is replaced by the model the native loader will actually see.
	using EditedModelCheck = void (*)(const std::filesystem::path&, const ModelInfo&);
	ModelInfo ReloadModelJson(const std::filesystem::path& model_path, EditedModelCheck check);
	void SaveEditedModelInfo(const std::filesystem::path& model_path, const ModelInfo& before, ModelInfo& candidate,
		EditedModelCheck check = nullptr);
	void SaveModelInfoJson(const std::filesystem::path& model_path, const ModelInfo& model);
}
