#pragma once
#include "WorkerPipe.hpp"
#include "Platform/Diagnostics.hpp"
#include <vector>
#include <thread>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#elif !defined(__ANDROID__)
#include <spawn.h>
#include <sys/wait.h>
#include <cerrno>
#include <signal.h>
extern char** environ;
#endif

namespace casioemu {
#ifdef __ANDROID__
bool LaunchAndroidCore(const std::string& instanceId, WorkerPipe& parent,
    std::function<void()> exited,std::function<void()>* cancel);
#endif
// Only the two child pipe ends are inherited. Never put the model or credentials on argv.
inline bool LaunchCore(const char* executable, const std::string& instanceId, WorkerPipe& parent, std::function<void()> exited, std::function<void()>* cancel = nullptr) {
	#ifdef __ANDROID__
    (void)executable;
    return LaunchAndroidCore(instanceId,parent,std::move(exited),cancel);
#else
    const auto logDirectory=logger::SessionDirectory();
#ifdef _WIN32
	std::wstring exe(32768, L'\0');
	auto length = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
	if (!length || length == exe.size()) return false;
	exe.resize(length);
	WorkerPipe child;
	if(!CreatePipe(&child.input.value,&parent.output.value,nullptr,65536) ||
		!CreatePipe(&parent.input.value,&child.output.value,nullptr,65536)) return false;
	HANDLE handles[]={child.input.value,child.output.value};
	for(auto handle:handles)
		if(!SetHandleInformation(handle,HANDLE_FLAG_INHERIT,HANDLE_FLAG_INHERIT)) return false;
	std::wstring cmd = L"\"" + exe + L"\" headless=1 worker=" +
		std::to_wstring(reinterpret_cast<uintptr_t>(handles[0])) + L"," +
		std::to_wstring(reinterpret_cast<uintptr_t>(handles[1]));
	if(!logDirectory.empty())cmd+=L" \"log_session="+logDirectory.wstring()+L"\"";
	cmd+=L" log_instance="+std::wstring(instanceId.begin(),instanceId.end());
	STARTUPINFOEXW si{};
	si.StartupInfo.cb=sizeof(si);
	SIZE_T size=0;
	InitializeProcThreadAttributeList(nullptr,1,0,&size);
	std::vector<unsigned char> storage(size);
	si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
	if(!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size)) return false;
	PROCESS_INFORMATION pi{};
	bool created=UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
		handles,sizeof(handles),nullptr,nullptr) && CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,
		CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,nullptr,&si.StartupInfo,&pi);
	DeleteProcThreadAttributeList(si.lpAttributeList);
	if(!created) return false;
	CloseHandle(pi.hThread);
	auto process=std::make_shared<std::pair<std::mutex,HANDLE>>();
	process->second=pi.hProcess;
	if(cancel)*cancel=[process]{
		std::lock_guard lock(process->first);
		if(process->second)TerminateProcess(process->second,1);
	};
	std::thread([process, exited,logDirectory,instanceId,pid=pi.dwProcessId] {
		WaitForSingleObject(process->second, INFINITE);
		{
			std::lock_guard lock(process->first);
			CloseHandle(process->second);
			process->second=nullptr;
		}
		exited();
		logger::WorkerExited(logDirectory,instanceId,pid);
	}).detach();
#else
	std::string exe(executable), mode("headless=1"), address("worker=ipc");
	std::string logSession="log_session="+logDirectory.string(),logInstance="log_instance="+instanceId;
	char* argv[] = {exe.data(), mode.data(), address.data(), logSession.data(),logInstance.data(),nullptr};
	pid_t pid;
	// Reserve 3 and 4 only in the child. Duplicate above both target FDs
	// first so an existing descriptor cannot be clobbered by dup2.
	auto makePipe=[](PipeEnd& in,PipeEnd& out) {
		int fd[2];
#ifdef __linux__
		if(pipe2(fd,O_CLOEXEC)) return false;
#else
		if(pipe(fd)) return false;
#endif
		in.value=fcntl(fd[0],F_DUPFD_CLOEXEC,5);
		out.value=fcntl(fd[1],F_DUPFD_CLOEXEC,5);
		::close(fd[0]); ::close(fd[1]);
		return in.value>=0 && out.value>=0;
	};
	static std::mutex spawnMutex;
	std::lock_guard spawnLock(spawnMutex);
	WorkerPipe child;
	if(!makePipe(child.input,parent.output)||!makePipe(parent.input,child.output)) return false;
	posix_spawn_file_actions_t actions;
	if(posix_spawn_file_actions_init(&actions)) return false;
	bool failed=posix_spawn_file_actions_adddup2(&actions,child.input.value,3) ||
		posix_spawn_file_actions_adddup2(&actions,child.output.value,4) ||
		posix_spawnp(&pid,executable,&actions,nullptr,argv,environ);
	posix_spawn_file_actions_destroy(&actions);
	if(failed) return false;
	if (!cancel) {
		std::thread([pid, exited,logDirectory,instanceId] {
			while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {}
			exited();
			logger::WorkerExited(logDirectory,instanceId,static_cast<unsigned long>(pid));
		}).detach();
	} else {
		auto child=std::make_shared<std::pair<std::mutex,pid_t>>();
		child->second=pid;
		*cancel=[child]{
			std::lock_guard lock(child->first);
			if(child->second>0)kill(child->second,SIGKILL);
		};
		std::thread([child,pid,exited,logDirectory,instanceId] {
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
			logger::WorkerExited(logDirectory,instanceId,static_cast<unsigned long>(pid));
		}).detach();
	}
#endif
	return true;
#endif
}
}
