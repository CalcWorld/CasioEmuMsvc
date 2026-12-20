#pragma once
#include <string>

namespace casioemu::server {
int runWorker(const std::string& endpoint, const char* executable);
}
