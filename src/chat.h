#pragma once
// One conversation with the chosen AI server, and the two ways of speaking to
// servers: Claude's Messages API, and the chat-completions API that OpenAI,
// Gemini, Ollama and llama.cpp share. Turns run on a worker thread.

#include "json.h"
#include "servers.h"
#include "tools.h"

#include <atomic>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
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
    bool        mismatched = false;    // a tool's input didn't fit its form (Claude 5.6): not used, asked again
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
// The conversation with each window's picture taken out (a word that one was there
// instead), as chats.json keeps it: a picture stays only in the conversation that's
// open (the API's history is only ever added to), never on the disk.
Json withoutPictures(const Json& messages);
// The conversation with Claude's own reasoning taken out, its words and tools kept. Each piece
// of it is good only after exactly what came before it (the API refuses it otherwise), and it
// can repeat what it read: it goes when a file's text is taken out, or the instructions change.
Json withoutThinking(const Json& messages);
// What those instructions (and the tools) are, in a few letters: to see that they've changed.
std::string instructionsMark(const ServerConfig& c);

// For a model on this PC: the request that has it read the instructions and tools
// every question starts with, ahead of the first one (a login script sends it).
// Empty for any other server.
std::string localWarmup(const ServerConfig& c);

// A question as the server is sent it: with the date and time where the person
// is, "…\n\n(Now: Monday 2026-12-21 09:30.)", so "tomorrow" and "Friday" need no
// tool (a small model forgets to ask). At the end, so all before it stays as the
// server has read it (the model on this PC reads the instructions at login).
std::string withNow(const std::string& question, std::time_t now);

std::vector<std::string> requestHeaders(const ServerConfig& c);
std::string requestPath(const ServerConfig& c);

// ── Answers streamed as they're written ───────────────────────────────────────

// Reads a streamed answer (server-sent events) from the bytes as they arrive and
// builds the answer the server would have sent whole, for readAnthropic or
// readOpenAi; the words go to `words` as they come.
class StreamReader {
public:
    StreamReader(Protocol p, std::function<void(const std::string&)> words);
    void feed(std::string_view bytes);
    void finish();                                  // the stream ended
    [[nodiscard]] bool streamed() const { return events_ > 0; }   // false: the server answered whole
    [[nodiscard]] const std::string& error() const { return error_; }   // an error sent in the stream
    [[nodiscard]] Json response() const;

private:
    struct Block {                  // a Claude content block, as it's filled in
        Json start;
        std::string text, thinking, signature, input_json;
        bool signed_ = false;
        std::vector<Json> citations;
    };
    struct Call {                   // a chat-completions tool call, as it's filled in
        std::string id, name, args;
        Json args_object;           // (Ollama sends an object)
    };
    void event(const std::string& name, const std::string& data);
    void anthropicEvent(const Json& e);
    void openAiEvent(const Json& e);
    Block& block(size_t i);

    Protocol protocol_;
    std::function<void(const std::string&)> words_;
    std::string pending_, event_name_, data_;
    bool has_data_ = false;
    int events_ = 0;
    std::string error_;
    // Claude
    Json message_ = Json::object();
    std::vector<Block> blocks_;
    Json stop_reason_, stop_details_;
    // chat completions
    std::string text_;
    std::vector<Call> calls_;
    Json finish_;
};

// ── The conversation ──────────────────────────────────────────────────────────

struct Callbacks {
    // A new answer starting (`said`: its first words) and, when it's streamed,
    // the words that follow it.
    std::function<void(const std::string& speaker, const std::string& said)> say;
    std::function<void(const std::string& more)> more;
    // "checking the weather…" (`passing`: it goes when the answer ends), or what went wrong.
    std::function<void(const std::string&, bool passing)> status;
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
    // Stops the answer being written. The words already shown stay in the
    // history, so "go on" carries on from them.
    void cancel() { cancelled_ = true; }
    [[nodiscard]] bool cancelled() const { return cancelled_.load(); }
    [[nodiscard]] bool unreached() const { return unreached_.load(); }   // the last question: its server didn't answer
    void clear();
    // What the server is sent each turn (in the configured protocol's form), to
    // keep; and putting a kept one back. Not while an answer is coming.
    [[nodiscard]] Json history() const;
    bool restore(Json messages, std::string mark = {});
    // The instructions the history was made with (instructionsMark), to keep with it.
    [[nodiscard]] std::string mark() const;

    // Runs one turn on a worker thread; callbacks are posted to the UI thread.
    // `file`: a file the person added to the question (FileText::block), or "".
    void ask(const std::string& text, Callbacks cb, const std::string& file = "");

private:
    void runTurn(const std::string& text, const std::string& file, const Callbacks& cb);

    mutable std::mutex m_;
    ServerConfig config_;
    bool configured_ = false;
    bool tools_unsupported_ = false;   // the local model said it can't use tools
    Json messages_ = Json::array();
    std::string mark_;                 // instructionsMark, as messages_ was made
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> unreached_{false};
};

}  // namespace assistant
