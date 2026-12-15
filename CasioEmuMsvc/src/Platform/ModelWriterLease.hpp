#pragma once
#include <filesystem>
#include <stdexcept>
#include <system_error>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace casioemu::platform {
	// Server workers and desktop instances may share the same installed device,
	// but never write its RAM, Flash and .snapshot files at the same time.
	// A crash releases the OS handle; the empty marker intentionally remains.
	class ModelWriterLease {
#if defined(_WIN32)
		HANDLE handle{INVALID_HANDLE_VALUE};
#elif !defined(__EMSCRIPTEN__)
		int descriptor{-1};
#endif
	public:
		explicit ModelWriterLease(const std::filesystem::path& directory) {
			if (directory.empty()) return;
			const auto file = directory / ".casioemu-session.lock";
#if defined(_WIN32)
			handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
			if (handle == INVALID_HANDLE_VALUE) {
				const auto error = GetLastError();
				if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION)
					throw std::runtime_error("Model is already running: " + directory.string());
				throw std::system_error(static_cast<int>(error), std::system_category(), "Cannot lock model session");
			}
#elif !defined(__EMSCRIPTEN__)
			descriptor = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
			if (descriptor < 0)
				throw std::system_error(errno, std::generic_category(), "Cannot lock model session");
			if (flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
				const auto error = errno;
				close(descriptor);
				descriptor = -1;
				if (error == EWOULDBLOCK || error == EAGAIN)
					throw std::runtime_error("Model is already running: " + directory.string());
				throw std::system_error(error, std::generic_category(), "Cannot lock model session");
			}
#endif
		}

		~ModelWriterLease() {
#if defined(_WIN32)
			if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
#elif !defined(__EMSCRIPTEN__)
			if (descriptor >= 0) close(descriptor);
#endif
		}
		ModelWriterLease(const ModelWriterLease&) = delete;
		ModelWriterLease& operator=(const ModelWriterLease&) = delete;
	};
}
