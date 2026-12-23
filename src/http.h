#pragma once
// HTTP(S) POSTs to the chosen AI server. The app is sandboxed and can't open
// sockets: the compositor connects for it (com.freebsdx.Fetch), to a server the
// person has agreed to on the desktop's card, and curl is handed the socket.

#include "servers.h"

#include <atomic>
#include <functional>
#include <string>
#include <string_view>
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
// `on_data`, if given, also gets a successful answer's bytes as they arrive (a
// streamed answer); the whole body is kept in the result either way.
HttpResult postJson(const Url& server, const std::string& path, const std::vector<std::string>& headers,
                    const std::string& body, const std::atomic<bool>& cancelled,
                    const std::function<void(std::string_view)>& on_data = {});

// What to tell the person when a server answered with an error.
// The server's own error words, if its answer has any.
std::string httpErrorMessage(const HttpResult& r);
std::string describeHttpError(const HttpResult& r, const std::string& server_name);

}  // namespace assistant
