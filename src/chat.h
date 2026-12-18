#pragma once
// One conversation with the chosen AI server, and the two ways of speaking to
// servers: Claude's Messages API, and the chat-completions API that OpenAI,
// Gemini, Ollama and llama.cpp share. Turns run on a worker thread.

#include "json.h"
#include "servers.h"
#include "tools.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace assistant {

// ── The protocols, as plain functions (tested without a network) ─────────────

struct ToolCall {
    std::string id;
    std::string name;
    Json        input;
    std::string bad_input;   // set when the arguments weren't JSON
};

struct Reply {
    std::string text;                  // the words, trimmed
    std::vector<ToolCall> calls;
    bool        cut_off = false;       // ran out of room
    bool        refused = false;
    Json        message;               // to append to the history, as the server gave it
    std::string error;                 // the answer couldn't be read
};

Json anthropicRequest(const ServerConfig& c, const char* system, const Json& messages);
Reply readAnthropic(const Json& response);
// The user message that carries every tool result.
Json anthropicResults(const std::vector<ToolCall>& calls, const std::vector<ToolOutput>& outputs);

Json openAiRequest(const ServerConfig& c, const char* system, const Json& messages, bool with_tools);
Reply readOpenAi(const Json& response);
// One "tool" message per result.
std::vector<Json> openAiResults(const std::vector<ToolCall>& calls, const std::vector<ToolOutput>& outputs);

std::vector<std::string> requestHeaders(const ServerConfig& c);
std::string requestPath(const ServerConfig& c);

// ── The conversation ──────────────────────────────────────────────────────────

struct Callbacks {
    std::function<void(const std::string& speaker, const std::string& said)> say;
    std::function<void(const std::string&)> status;   // "checking the weather…", errors
    std::function<void()> finished;
};

class Conversation {
public:
    // Talk to this server from the next question. A different server (or way of
    // speaking) starts a new conversation: true if it did.
    bool configure(const ServerConfig& c);
    [[nodiscard]] bool configured() const;
    [[nodiscard]] ServerConfig config() const;

    [[nodiscard]] bool busy() const { return busy_.load(); }
    void cancel() { cancelled_ = true; }
    void clear();

    // Runs one turn on a worker thread; callbacks are posted to the UI thread.
    void ask(const std::string& text, Callbacks cb);

private:
    void runTurn(const std::string& text, const Callbacks& cb);

    mutable std::mutex m_;
    ServerConfig config_;
    bool configured_ = false;
    bool tools_unsupported_ = false;   // the local model said it can't use tools
    Json messages_ = Json::array();
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancelled_{false};
};

}  // namespace assistant
