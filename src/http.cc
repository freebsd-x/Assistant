#include "http.h"

#include <xkit/fetch.h>

#include <curl/curl.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>

namespace assistant {

namespace {

std::string g_ca_certs;

struct Brokered {
    const Url*  server = nullptr;
    std::string error;   // from the compositor, which curl doesn't know about
};

curl_socket_t openBrokered(void* data, curlsocktype, curl_sockaddr*) {
    auto* b = static_cast<Brokered*>(data);
    // The first time, the desktop asks the person whether this server may be
    // reached: give them time to answer.
    fbx::xkit::ConnectResult r = fbx::xkit::connectBlocking(b->server->host, b->server->port, std::chrono::minutes(2));
    if (!r.ok()) {
        const std::string where = b->server->host + ":" + std::to_string(b->server->port);
        if (r.status == fbx::shared::FetchStatus::Denied)
            b->error = "the desktop didn't allow connecting to " + where +
                       (r.error.empty() ? "" : " (" + r.error + ")") +
                       ". If you said no by mistake, allow the Assistant's network access in Settings, Privacy.";
        else
            b->error = r.error.empty() ? "couldn't connect to " + where : r.error;
        return CURL_SOCKET_BAD;
    }
    return r.socket.release();   // curl closes it
}

int alreadyConnected(void*, curl_socket_t, curlsocktype) { return CURL_SOCKOPT_ALREADY_CONNECTED; }

struct Sink {
    CURL*        curl = nullptr;
    std::string* body = nullptr;
    const std::function<void(std::string_view)>* on_data = nullptr;
};

size_t collect(char* ptr, size_t sz, size_t n, Sink* sink) {
    sink->body->append(ptr, sz * n);
    if (*sink->on_data) {
        long status = 0;
        curl_easy_getinfo(sink->curl, CURLINFO_RESPONSE_CODE, &status);
        if (status >= 200 && status < 300) (*sink->on_data)(std::string_view(ptr, sz * n));
    }
    return sz * n;
}

}  // namespace

void prepareHttp() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    std::vector<std::string> places;
    for (const char* var : {"CURL_CA_BUNDLE", "SSL_CERT_FILE"})
        if (const char* p = std::getenv(var)) places.emplace_back(p);
    places.emplace_back("/etc/ssl/cert.pem");
    places.emplace_back("/usr/local/share/certs/ca-root-nss.crt");
    for (const auto& place : places) {
        std::ifstream f(place, std::ios::binary);
        if (!f) continue;
        g_ca_certs.assign(std::istreambuf_iterator<char>(f), {});
        if (!g_ca_certs.empty()) return;
    }
    std::cerr << "[Assistant] no trusted certificates found: https will fail\n";
}

HttpResult postJson(const Url& server, const std::string& path, const std::vector<std::string>& headers,
                    const std::string& body, const std::atomic<bool>& cancelled,
                    const std::function<void(std::string_view)>& on_data) {
    HttpResult res;
    CURL* curl = curl_easy_init();
    if (!curl) { res.error = "couldn't start a connection"; return res; }

    Brokered b;
    b.server = &server;
    // curl believes it connects here; the socket is the compositor's.
    const std::string resolve_entry = server.host + ":" + std::to_string(server.port) + ":127.0.0.1";
    curl_slist* resolve = curl_slist_append(nullptr, resolve_entry.c_str());
    curl_slist* hdrs = curl_slist_append(nullptr, "content-type: application/json");
    for (const std::string& h : headers) hdrs = curl_slist_append(hdrs, h.c_str());
    const std::string url = urlText(server) + path;

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, server.https ? "https" : "http");
    curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve);
    curl_easy_setopt(curl, CURLOPT_OPENSOCKETFUNCTION, openBrokered);
    curl_easy_setopt(curl, CURLOPT_OPENSOCKETDATA, &b);
    curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, alreadyConnected);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);   // a redirect would need another socket
    curl_blob certs{g_ca_certs.data(), g_ca_certs.size(), CURL_BLOB_NOCOPY};
    curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &certs);
    curl_easy_setopt(curl, CURLOPT_CAPATH, nullptr);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    Sink sink{curl, &res.body, &on_data};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 900L);   // a local model on a CPU can take minutes
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION,
        +[](void* p, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
            return static_cast<const std::atomic<bool>*>(p)->load() ? 1 : 0;
        });
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(&cancelled));

    const CURLcode rc = curl_easy_perform(curl);
    if (rc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status);
    else res.error = b.error.empty() ? curl_easy_strerror(rc) : b.error;

    curl_slist_free_all(hdrs);
    curl_slist_free_all(resolve);
    curl_easy_cleanup(curl);
    return res;
}

std::string describeHttpError(const HttpResult& r, const std::string& server_name) {
    // Most servers answer {"error": {"message": …}}; some wrap it in a list.
    Json j;
    std::string msg;
    if (Json::parse(r.body, j)) {
        const Json& e = j.isArray() ? j[0]["error"] : j["error"];
        msg = e.isString() ? e.str() : e["message"].str();
    }
    if (msg.size() > 300) msg = msg.substr(0, 300) + "…";
    switch (r.status) {
    case 401: return "The key was refused by " + server_name + ". Check it in Settings.";
    case 403: return server_name + " didn't allow that." + (msg.empty() ? "" : " (" + msg + ")");
    case 404: return server_name + " says it doesn't have that." + (msg.empty() ? " Check the address and model in Settings." : " (" + msg + ")");
    case 429: return "Too many requests to " + server_name + " right now; wait a moment and try again.";
    case 529: return server_name + " is busy right now; try again in a minute.";
    default: break;
    }
    if (r.status >= 500) return server_name + " had a problem (" + std::to_string(r.status) + "). Try again.";
    return server_name + " said: " + (msg.empty() ? "error " + std::to_string(r.status) : msg);
}

}  // namespace assistant
