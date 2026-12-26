#pragma once
// Conversations kept between runs, in chats.json in the Assistant's folder (0600):
// the newest kKeep of them. Each keeps what was shown (to put back on screen) and
// what the server was sent (to carry on where it left off), but not the text of a
// file it read. Kept on this computer only; the person can delete one, or all.

#include "json.h"
#include "servers.h"

#include <cstdint>
#include <string>
#include <vector>

namespace assistant {

struct Turn {
    std::string who;    // "You", or the server's name ("Claude", "Local model")
    std::string text;
};

struct Chat {
    std::string id;               // unique among them; also when it began
    std::string title;            // from its first question
    int64_t     updated = 0;      // seconds since 1970
    std::string server;           // the server id it was with ("anthropic", "llamacpp")
    Protocol    protocol = Protocol::Anthropic;
    Json        messages = Json::array();   // in that protocol's form
    std::string mark;             // the instructions they were made with (chat.h, instructionsMark)
    std::vector<Turn> turns;
};

class ChatLog {
public:
    static constexpr size_t kKeep = 30;

    // What chats.json holds; something unreadable is an empty log.
    void load(const std::string& text);
    [[nodiscard]] std::string dump() const;

    // Newest first.
    [[nodiscard]] const std::vector<Chat>& chats() const { return chats_; }
    [[nodiscard]] const Chat* find(const std::string& id) const;
    // Adds it, or replaces the one with its id; it goes to the top. Past kKeep,
    // the oldest go.
    void put(Chat c);
    bool remove(const std::string& id);
    void clear() { chats_.clear(); }

private:
    std::vector<Chat> chats_;
};

// A title from the first question: one line, at most `most` characters (not bytes).
std::string chatTitle(const std::string& question, size_t most = 48);
// A new id, from the time.
std::string newChatId(int64_t now_ms);

// The history again, as plain words, for a server that speaks another protocol than
// the one the chat was with: what each side said, without tool calls. It starts
// with a question, and each side takes its turn.
Json plainMessages(const std::vector<Turn>& turns);

}  // namespace assistant
