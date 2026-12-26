#include "servers.h"
#include "store.h"

#include <xkit/translator.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace assistant {

const std::vector<Preset>& presets() {
    static const std::vector<Preset> p = {
        {"anthropic", "Claude (Anthropic)", "Claude", Protocol::Anthropic, "https://api.anthropic.com/v1", true,
         "Claude API key (sk-ant-…)", ""},
        {"openai", "ChatGPT (OpenAI)", "ChatGPT", Protocol::OpenAi, "https://api.openai.com/v1", true,
         "OpenAI API key (sk-…)", "Model name, from OpenAI's model list"},
        {"gemini", "Gemini (Google)", "Gemini", Protocol::OpenAi,
         "https://generativelanguage.googleapis.com/v1beta/openai", true,
         "Gemini API key, from Google AI Studio", "Model name, from Google's Gemini model list"},
        {"ollama", "Ollama on this PC", "Assistant", Protocol::OpenAi, "http://localhost:11434/v1", false,
         "No key needed", "A model you've pulled (ollama list)"},
        {"llamacpp", "llama.cpp on this PC", "Assistant", Protocol::OpenAi, "http://localhost:8080/v1", false,
         "No key needed", "Any name: the server runs one model"},
        {"custom-openai", "Other server (OpenAI-style)", "Assistant", Protocol::OpenAi, "", false,
         "API key, if the server needs one", "Model name"},
        {"custom-anthropic", "Other server (Claude-style)", "Assistant", Protocol::Anthropic, "", false,
         "API key, if the server needs one", "Model name"},
    };
    return p;
}

const Preset& presetFor(const std::string& id) {
    for (const Preset& p : presets())
        if (id == p.id) return p;
    return presets().front();
}

const std::vector<ClaudeModel>& claudeModels() {
    // Prices per million tokens (input / output), as of December 2026.
    static const std::vector<ClaudeModel> m = {
        {"claude-haiku-5-5", "Haiku 5.5 — fastest, cheapest, the default ($0.10 / $0.50)", false},
        {"claude-sonnet-5-6", "Sonnet 5.6 — balanced ($2 / $10)", true},
        {"claude-opus-5-6", "Opus 5.6 — smart ($4 / $20)", true},
        {"claude-fable-5-2", "Fable 5.2 — most capable ($8 / $40)", true},
        {"claude-sonnet-5-5", "Sonnet 5.5 — the one before ($2 / $10)", true},
        {"claude-opus-5-5", "Opus 5.5 — the one before ($4 / $20)", true},
    };
    return m;
}

bool isLocalHost(const std::string& host) {
    if (host == "localhost" || host.ends_with(".localhost") || host.ends_with(".local") ||
        host.ends_with(".lan") || host.ends_with(".home") || host.ends_with(".internal"))
        return true;
    // IPv4: this machine and the private ranges.
    unsigned a, b, c, d;
    char tail;
    if (std::sscanf(host.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return false;
    return a == 127 || a == 10 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b <= 31);
}

bool parseUrl(const std::string& text_in, Url& out, std::string& why) {
    std::string text = text_in;
    while (!text.empty() && (text.back() == '/' || text.back() == ' ')) text.pop_back();
    while (!text.empty() && text.front() == ' ') text.erase(0, 1);
    Url u;
    std::string rest;
    std::string lower = text.substr(0, 8);
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.starts_with("https://")) { u.https = true; rest = text.substr(8); u.port = 443; }
    else if (lower.starts_with("http://")) { u.https = false; rest = text.substr(7); u.port = 80; }
    else { why = fbx::xkit::tr("The address must start with https:// (or http:// for this computer or your network)."); return false; }

    const size_t slash = rest.find('/');
    std::string authority = rest.substr(0, slash);
    u.path = slash == std::string::npos ? "" : rest.substr(slash);
    if (authority.empty() || authority.find_first_of("@[]?#") != std::string::npos) {
        why = fbx::xkit::tr("That isn't a server address.");
        return false;
    }
    if (const size_t colon = authority.find(':'); colon != std::string::npos) {
        const std::string digits = authority.substr(colon + 1);
        authority.resize(colon);
        if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != std::string::npos ||
            std::stoul(digits) > 65535) {
            why = fbx::xkit::tr("The port in the address isn't a number from 1 to 65535.");
            return false;
        }
        u.port = static_cast<uint16_t>(std::stoul(digits));
    }
    for (char& c : authority) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-') {
            why = fbx::xkit::tr("That isn't a server address.");
            return false;
        }
    }
    if (authority.size() > 63 || authority.front() == '.' || authority.back() == '.') {
        why = fbx::xkit::tr("That isn't a server address.");
        return false;
    }
    u.host = authority;
    if (u.port != 443 && u.port < 1024) {
        why = fbx::xkit::tr("The desktop allows port 443, or 1024 and up.");
        return false;
    }
    if (!u.https && !isLocalHost(u.host)) {
        why = fbx::xkit::tr("Use https:// for a server on the internet: http:// would send your key unprotected.");
        return false;
    }
    for (char c : u.path)
        if (static_cast<unsigned char>(c) <= 0x20 || c == '?' || c == '#') {
            why = fbx::xkit::tr("The address's path can't have spaces, '?' or '#'.");
            return false;
        }
    out = u;
    return true;
}

std::string urlText(const Url& u) {
    const bool default_port = (u.https && u.port == 443) || (!u.https && u.port == 80);
    return std::string(u.https ? "https://" : "http://") + u.host +
           (default_port ? "" : ":" + std::to_string(u.port)) + u.path;
}

ServerSettings& Settings::of(const std::string& id) {
    for (auto& [k, v] : by_server)
        if (k == id) return v;
    by_server.emplace_back(id, ServerSettings{});
    return by_server.back().second;
}

ServerSettings Settings::get(const std::string& id) const {
    for (const auto& [k, v] : by_server)
        if (k == id) return v;
    return {};
}

Json Settings::toJson() const {
    Json j = Json::object();
    j.set("server", server);
    if (!name.empty()) j.set("name", name);
    if (speak != "off") j.set("speak", speak);
    if (!follow_up) j.set("follow_up", false);
    if (!voice_server.empty()) j.set("voice_server", voice_server);
    Json all = Json::object();
    for (const auto& [id, s] : by_server) {
        Json o = Json::object();
        if (!s.url.empty()) o.set("url", s.url);
        if (!s.model.empty()) o.set("model", s.model);
        if (!s.key.empty()) o.set("key", s.key);
        if (s.pictures) o.set("pictures", true);
        all.set(id, std::move(o));
    }
    j.set("servers", std::move(all));
    return j;
}

Settings Settings::fromJson(const Json& j) {
    Settings s;
    if (!j["server"].str().empty()) s.server = presetFor(j["server"].str()).id;
    s.name = cleanName(j["name"].str());
    if (const std::string sp = j["speak"].str(); sp == "voice" || sp == "always") s.speak = sp;
    s.follow_up = j["follow_up"].boolean(true);
    s.voice_server = j["voice_server"].str();
    for (const auto& [id, o] : j["servers"].fields()) {
        if (presetFor(id).id != id) continue;   // a server no longer offered
        ServerSettings& e = s.of(id);
        e.url = o["url"].str();
        e.model = o["model"].str();
        e.key = o["key"].str();
        e.pictures = o["pictures"].boolean(false);
    }
    return s;
}

std::string cleanName(const std::string& typed) {
    std::string out;
    size_t chars = 0;
    for (size_t i = 0; i < typed.size();) {
        const auto c = static_cast<unsigned char>(typed[i]);
        size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + len > typed.size()) break;
        if (c < 0x20 || c == 0x7f) { out += ' '; ++i; continue; }   // one line
        if (chars == 24) break;
        out.append(typed, i, len);
        ++chars;
        i += len;
    }
    const auto first = out.find_first_not_of(' ');
    if (first == std::string::npos) return "";
    return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

ServerSettings shownFor(const Settings& s, const std::string& id) {
    const Preset& p = presetFor(id);
    const ServerSettings kept = s.get(p.id);
    ServerSettings e;
    e.url = kept.url.empty() ? p.base_url : kept.url;
    e.model = kept.model;
    e.key = kept.key;
    if (id == "anthropic") {
        const auto& all = claudeModels();
        if (std::none_of(all.begin(), all.end(), [&](const ClaudeModel& m) { return e.model == m.id; })) e.model = all.front().id;
    }
    return e;
}

SettingsDraft draftOf(const Settings& s) {
    return {s.name, s.speak, s.follow_up, presetFor(s.server).id, shownFor(s, s.server)};
}

bool keep(const SettingsDraft& d, Settings& s, std::string& why) {
    const Preset& p = presetFor(d.server);
    ServerSettings e = s.get(p.id);   // (with what's only set by hand: pictures)
    e.url.clear();
    if (const std::string url = trim(d.at.url); url != p.base_url) {   // a preset's own address isn't kept: it can change with an update
        Url parsed;
        if (!parseUrl(url, parsed, why)) return false;
        e.url = url;
    }
    e.model = trim(d.at.model);
    e.key = trim(d.at.key);
    s.server = p.id;
    s.of(p.id) = e;
    s.name = cleanName(d.name);
    s.speak = d.speak;
    s.follow_up = d.follow_up;
    return true;
}

bool resolve(const Settings& s, ServerConfig& out, std::string& why) {
    const Preset& p = presetFor(s.server);
    const ServerSettings e = s.get(p.id);
    ServerConfig c;
    c.id = p.id;
    c.speaker = s.name.empty() ? std::string(p.speaker) : s.name;
    c.name = s.name;
    c.protocol = p.protocol;
    const std::string url = e.url.empty() ? p.base_url : e.url;
    if (url.empty()) { why = fbx::xkit::tr("Enter the server's address in Settings."); return false; }
    if (!parseUrl(url, c.url, why)) return false;
    c.key = e.key;
    c.pictures = e.pictures;
    if (p.needs_key && c.key.empty()) { why = fbx::xkit::trf("Add your key for {0} in Settings.", {fbx::xkit::tr(p.label)}); return false; }
    c.model = e.model;
    if (c.id == "anthropic") {
        bool known = false;
        for (const ClaudeModel& m : claudeModels())
            if (c.model == m.id) { known = true; c.fallbacks = m.fallbacks; }
        if (!known) c.model = kDefaultClaudeModel;   // Haiku: no fallbacks
    }
    if (c.model.empty()) { why = fbx::xkit::trf("Enter the model's name for {0} in Settings.", {fbx::xkit::tr(p.label)}); return false; }
    out = c;
    return true;
}

bool seesPictures(const ServerConfig& c) {
    const bool cloud = c.id == "anthropic" || c.id == "openai" || c.id == "gemini";
    return c.pictures || (cloud && !isLocalHost(c.url.host));
}

std::string providerOf(const ServerConfig& c) {
    if (isLocalHost(c.url.host)) return fbx::xkit::tr("the AI on this computer");
    if (c.id == "anthropic") return "Anthropic";
    if (c.id == "openai") return "OpenAI";
    if (c.id == "gemini") return "Google";
    return c.url.host.empty() ? std::string("the AI's server") : c.url.host;
}

}  // namespace assistant
