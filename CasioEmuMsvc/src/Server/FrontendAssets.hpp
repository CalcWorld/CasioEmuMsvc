#pragma once
#include "Transport/Transport.hpp"

namespace casioemu::server {
void serveEmbedded(const net::Request& req, net::Response& res, std::string_view path, bool immutable);
}
