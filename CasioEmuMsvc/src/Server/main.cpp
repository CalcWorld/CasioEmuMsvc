#include "Arguments.hpp"
#include "Platform/Diagnostics.hpp"

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
	SetConsoleOutputCP(CP_UTF8);
	const bool fineTimer = timeBeginPeriod(1) == TIMERR_NOERROR;
#endif
	auto args = casioemu::ParseNativeArguments(argc, argv);
	const bool worker=args.contains("worker");
	if(!worker)casioemu::logger::AttachHeadlessConsole();
	casioemu::logger::Session diagnostics(worker?casioemu::logger::Process::Worker:
		casioemu::logger::Process::Headless,args);
	const int result = RunWebServer(args, argv[0]);
#ifdef _WIN32
	if (fineTimer) timeEndPeriod(1);
#endif
	return result;
}
