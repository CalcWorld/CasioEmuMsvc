#pragma once
#include <cstdio>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace casioemu::server {
// The launcher returns only when the detached server has bound its socket.
// Keep the working directory so relative model and frontend paths are unchanged.
class Background {
#ifdef _WIN32
	HANDLE event=nullptr;
#else
	int notify=-1;
#endif
public:
	// Returns the server PID to the parent, zero in the server.
	unsigned detach() {
#ifdef _WIN32
		constexpr auto key=L"CASIOEMU_BACKGROUND_READY";
		wchar_t inherited[96]{};
		auto length=GetEnvironmentVariableW(key,inherited,96);
		if (length) {
			SetEnvironmentVariableW(key,nullptr);
			if (length>=96 || !(event=OpenEventW(EVENT_MODIFY_STATE,FALSE,inherited)))
				throw std::runtime_error("Invalid background startup event");
			return 0;
		}
		const auto name=L"Local\\CasioEmuReady-"+std::to_wstring(GetCurrentProcessId());
		event=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
		if (!event || !SetEnvironmentVariableW(key,name.c_str()))
			throw std::runtime_error("Cannot prepare background startup");
		std::wstring command=GetCommandLineW();
		std::wstring exe(32768,L'\0');
		exe.resize(GetModuleFileNameW(nullptr,exe.data(),static_cast<DWORD>(exe.size())));
		STARTUPINFOW startup{};
		startup.cb=sizeof(startup);
		PROCESS_INFORMATION child{};
		bool started=CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,
			CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child);
		SetEnvironmentVariableW(key,nullptr);
		if (!started) throw std::runtime_error("Cannot launch background server");
		CloseHandle(child.hThread);
		HANDLE handles[]={event,child.hProcess};
		const auto result=WaitForMultipleObjects(2,handles,FALSE,INFINITE);
		CloseHandle(child.hProcess);
		if (result!=WAIT_OBJECT_0) throw std::runtime_error("Background startup failed; retry with background=0");
		return child.dwProcessId;
#else
		int channel[2];
		if (pipe(channel)) throw std::runtime_error("Cannot create startup pipe");
		const auto pid=fork();
		if (pid<0) {
			close(channel[0]); close(channel[1]);
			throw std::runtime_error("Cannot fork background server");
		}
		if (pid) {
			close(channel[1]);
			char ready=0;
			ssize_t n;
			do { n=read(channel[0],&ready,1); } while(n<0 && errno==EINTR);
			close(channel[0]);
			if (n!=1 || !ready) throw std::runtime_error("Background startup failed; retry with background=0");
			return pid;
		}
		close(channel[0]);
		notify=fcntl(channel[1],F_DUPFD_CLOEXEC,3);
		close(channel[1]);
		if (notify<0 || setsid()<0) _exit(1);
		const int nullfd=open("/dev/null",O_RDWR);
		if (nullfd<0) _exit(1);
		for (int i=0;i<3;++i) if (dup2(nullfd,i)<0) _exit(1);
		if (nullfd>2) close(nullfd);
		return 0;
#endif
	}

	void ready() {
#ifdef _WIN32
		if (event) {
			SetEvent(event);
			CloseHandle(event);
			event=nullptr;
		}
#else
		if (notify>=0) {
			while (write(notify,"\1",1)<0 && errno==EINTR) {}
			close(notify);
			notify=-1;
		}
#endif
	}

	~Background() {
#ifdef _WIN32
		if (event) CloseHandle(event);
#else
		if (notify>=0) close(notify);
#endif
	}
};
}
