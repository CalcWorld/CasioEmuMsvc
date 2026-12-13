#pragma once
#include <string>
#include <thread>
#include <functional>
#ifdef _WIN32
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <cerrno>
extern char** environ;
#endif

namespace casioemu {
// Spawn the same binary, never a shell. Only the generated loopback endpoint
// goes on the command line. The parent sends the selected path after attach.
inline bool LaunchCore(const char* executable, std::string endpoint, std::function<void()> exited) {
#ifdef _WIN32
	std::wstring exe(32768, L'\0');
	auto length = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
	if (!length || length == exe.size()) return false;
	exe.resize(length);
	std::wstring cmd = L"\"" + exe + L"\" headless=1 worker=" + std::wstring(endpoint.begin(), endpoint.end());
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
		nullptr, nullptr, &si, &pi)) return false;
	CloseHandle(pi.hThread);
	std::thread([process = pi.hProcess, exited] {
		WaitForSingleObject(process, INFINITE);
		CloseHandle(process);
		exited();
	}).detach();
#else
	std::string exe(executable), mode("headless=1"), address("worker=" + endpoint);
	char* argv[] = {exe.data(), mode.data(), address.data(), nullptr};
	pid_t pid;
	if (posix_spawnp(&pid, executable, nullptr, nullptr, argv, environ) != 0) return false;
	std::thread([pid, exited] {
		while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {}
		exited();
	}).detach();
#endif
	return true;
}
}

