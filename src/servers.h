#pragma once
// Which AI server the Assistant talks to: the choices offered, where each is,
// and the person's settings for them (address, model, key), kept in
// settings.json in the Assistant's folder. No desktop or network code here.

#include "json.h"

#include <cstdint>
#include <string>
#include <vector>

namespace assistant {

// How a server is spoken to.
enum class Protocol {
    Anthropic,   // Claude's Messages API: POST <base>/messages
    OpenAi,      // the chat-completions API many servers share: POST <base>/chat/completions
};

struct Preset {
    const char* id;
    const char* label;        // in the Server list
    const char* speaker;      // who answers, in the conversation ("Claude:")
    Protocol    protocol;
    const char* base_url;     // "" for one the person enters
    bool        needs_key;
    const char* key_hint;     // the key field's placeholder
    const char* model_hint;   // the model field's placeholder (not Claude's: that's a list)
};

const std::vector<Preset>& presets();
const Preset& presetFor(const std::string& id);   // the first (Claude) if unknown

// Claude's models, cheapest first; Haiku is the default.
struct ClaudeModel {
    const char* id;
    const char* label;
    bool        fallbacks;   // server-side refusal fallbacks (Haiku has none)
};
const std::vector<ClaudeModel>& claudeModels();
inline constexpr const char* kDefaultClaudeModel = "claude-haiku-5-5";

// An address an AI server can be at. Plain http only for this computer or the
// local network (a key shouldn't cross the internet in the clear); 443 or a port
// of 1024 and up, as the desktop allows.
struct Url {
    bool        https = true;
    std::string host;
    uint16_t    port = 443;
    std::string path;   // the base, no trailing '/': "/v1"
};
bool parseUrl(const std::string& text, Url& out, std::string& why);
bool isLocalHost(const std::string& host);
std::string urlText(const Url& u);   // back to "https://host[:port]/path"

// The person's settings for one server.
struct ServerSettings {
    std::string url;     // as entered ("" for a preset: its own)
    std::string model;
    std::string key;
    // Its model takes pictures (a vision model on this PC or on another server): set by
    // hand in settings.json ("pictures": true). The cloud presets that do, always do.
    bool pictures = false;
};

struct Settings {
    std::string server = "anthropic";                       // a preset id
    std::string name;                                       // what the person calls it ("" : the server's own)
    std::string speak = "off";                              // answers read aloud: "off", "voice" (asked by voice), "always"
    bool follow_up = true;                                  // after a spoken answer to a spoken question, listen for more
    std::string voice_server;                               // the voice helper ("": defaultVoiceServer())
    std::vector<std::pair<std::string, ServerSettings>> by_server;

    ServerSettings& of(const std::string& id);
    [[nodiscard]] ServerSettings get(const std::string& id) const;
    Json toJson() const;
    static Settings fromJson(const Json& j);
};

// The settings as they're being changed: nothing is in use until it's kept.
struct SettingsDraft {
    std::string name;
    std::string speak = "off";
    bool follow_up = true;
    std::string server;      // the one shown
    ServerSettings at;       // its address, model and key, as shown
};
// What's kept for a server as it's shown: a preset's own address, one of Claude's models.
ServerSettings shownFor(const Settings& s, const std::string& id);
SettingsDraft draftOf(const Settings& s);
// Into the settings; false (and why), with them as they were, if its address isn't one.
bool keep(const SettingsDraft& d, Settings& s, std::string& why);

// Everything the conversation needs to talk to the chosen server, or why it can't.
struct ServerConfig {
    std::string id;
    std::string speaker;      // its name in the conversation: the person's choice, else the server's
    std::string name;         // the person's choice, or ""
    Protocol    protocol = Protocol::Anthropic;
    Url         url;
    std::string model;
    std::string key;
    bool        fallbacks = false;
    bool        pictures = false;   // ServerSettings::pictures
};
bool resolve(const Settings& s, ServerConfig& out, std::string& why);
// Whether its model can be sent a picture (a window: look_at_window): the cloud ones that
// take them (Claude, ChatGPT, Gemini), and another only if it's said to ("pictures").
bool seesPictures(const ServerConfig& c);
// Whose computers what's sent goes to, as the person is told: "Anthropic", the host, or
// "the AI on this computer".
std::string providerOf(const ServerConfig& c);

// A name as the person typed it, made fit to keep: trimmed, one line, at most
// 24 characters (whole ones). "" if nothing's left.
std::string cleanName(const std::string& typed);

}  // namespace assistant
