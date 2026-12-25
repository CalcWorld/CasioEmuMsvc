#pragma once
#include <string>
#ifdef __ANDROID__
#include "WorkerPipe.hpp"
#endif

namespace casioemu::server {
int runWorker(const std::string& endpoint, const char* executable);
#ifdef __ANDROID__
int runWorker(WorkerPipe link,const char* executable);
#endif
}
