#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <stdexcept>
#include <vector>

namespace casioemu {
	// Diagnostic names only: a stored model may reference a path from another
	// operating system. Never use this to resolve or validate an asset path.
	inline std::string ModelResourceNameForLog(std::string_view name) {
		const auto separator=name.find_last_of("/\\");
		return std::string(name.substr(separator==std::string_view::npos?0:separator+1));
	}
	struct ModelDiagnosticError : std::runtime_error {
		std::string diagnostic;
		ModelDiagnosticError(const std::string& message,const std::string& log_message)
			: std::runtime_error(message),diagnostic(log_message) {}
	};
	class ModelResourceStore {
	public:
		virtual ~ModelResourceStore() = default;
		virtual bool Exists(std::string_view name) const = 0;
		virtual std::vector<std::uint8_t> Read(std::string_view name) const = 0;
		virtual void WriteSession(std::string_view name, const std::vector<std::uint8_t>& data) = 0;
	};

	class MemoryModelResourceStore final : public ModelResourceStore {
	public:
		explicit MemoryModelResourceStore(std::map<std::string, std::vector<std::uint8_t>> resources);
		bool Exists(std::string_view name) const override;
		std::vector<std::uint8_t> Read(std::string_view name) const override;
		void WriteSession(std::string_view name, const std::vector<std::uint8_t>& data) override;

	private:
		mutable std::mutex mutex_;
		std::map<std::string, std::vector<std::uint8_t>> resources_;
		std::map<std::string, std::vector<std::uint8_t>> session_;
	};
}
