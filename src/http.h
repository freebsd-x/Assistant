#pragma once
// HTTP(S) POSTs to the chosen AI server. The app is sandboxed and can't open
// sockets: the compositor connects for it (com.freebsdx.Fetch), to a server the
// person has agreed to on the desktop's card, and curl is handed the socket.

#include "servers.h"

#include <atomic>
#include <string>
#include <vector>

namespace assistant {

// Before the sandbox: the trusted certificates, and curl's own set-up.
void prepareHttp();

struct HttpResult {
    long        status = 0;
    std::string body;
    std::string error;   // set when there was no HTTP answer at all
};

// Blocking, for worker threads. `path` is appended to the server's base path.
HttpResult postJson(const Url& server, const std::string& path, const std::vector<std::string>& headers,
                    const std::string& body, const std::atomic<bool>& cancelled);

// What to tell the person when a server answered with an error.
std::string describeHttpError(const HttpResult& r, const std::string& server_name);

}  // namespace assistant
