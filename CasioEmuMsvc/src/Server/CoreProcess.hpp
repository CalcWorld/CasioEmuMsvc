#pragma once
#include <string>
#include <thread>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <cerrno>
#include <signal.h>
extern char** environ;
#endif

namespace casioemu {
// Spawn the same binary, never a shell. Only the generated loopback endpoint
// goes on the command line. The parent sends the selected path after attach.
inline bool LaunchCore(const char* executable, std::string endpoint, std::function<void()> exited, std::function<void()>* cancel = nullptr) {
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
	auto process=std::make_shared<std::pair<std::mutex,HANDLE>>();
	process->second=pi.hProcess;
	if(cancel)*cancel=[process]{
		std::lock_guard lock(process->first);
		if(process->second)TerminateProcess(process->second,1);
	};
	std::thread([process, exited] {
		WaitForSingleObject(process->second, INFINITE);
		{
			std::lock_guard lock(process->first);
			CloseHandle(process->second);
			process->second=nullptr;
		}
		exited();
	}).detach();
#else
	std::string exe(executable), mode("headless=1"), address("worker=" + endpoint);
	char* argv[] = {exe.data(), mode.data(), address.data(), nullptr};
	pid_t pid;
	if (posix_spawnp(&pid, executable, nullptr, nullptr, argv, environ) != 0) return false;
	if (!cancel) {
		std::thread([pid, exited] {
			while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {}
			exited();
		}).detach();
	} else {
		auto child=std::make_shared<std::pair<std::mutex,pid_t>>();
		child->second=pid;
		*cancel=[child]{
			std::lock_guard lock(child->first);
			if(child->second>0)kill(child->second,SIGKILL);
		};
		std::thread([child,pid,exited] {
			// Observe without reaping so the PID remains reserved until the
			// cancellation handle is invalidated under the same lock.
			siginfo_t info{};
			while(waitid(P_PID,pid,&info,WEXITED|WNOWAIT)==-1 && errno==EINTR) {}
			{
				std::lock_guard lock(child->first);
				child->second=0;
				while(waitpid(pid,nullptr,0)==-1 && errno==EINTR) {}
			}
			exited();
		}).detach();
	}
#endif
	return true;
}
}

