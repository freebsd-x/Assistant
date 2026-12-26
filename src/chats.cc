#include "chats.h"

#include "chat.h"

#include "tools.h"

#include <algorithm>

namespace assistant {

namespace {

// A file's text isn't kept on disk: only its first line, and a word that it was
// there (tools.h). In a question it was added to, or a tool's answer: Claude's
// tool_result and text blocks, or a message's own text.
Json withoutFileText(const Json& messages) {
    Json out = Json::array();
    for (const Json& m : messages.items()) {
        Json copy = m;
        if (m.isObject() && m["content"].isString()) {
            copy.set("content", withoutText(m["content"].str()));
        } else if (m.isObject() && m["content"].isArray()) {
            Json blocks = Json::array();
            for (const Json& b : m["content"].items()) {
                Json block = b;
                if (b["type"].str() == "tool_result" && b["content"].isString())
                    block.set("content", withoutText(b["content"].str()));
                else if (b["type"].str() == "text" && b["text"].isString())
                    block.set("text", withoutText(b["text"].str()));
                blocks.push(std::move(block));
            }
            copy.set("content", std::move(blocks));
        }
        out.push(std::move(copy));
    }
    return out;
}

const char* protocolName(Protocol p) { return p == Protocol::OpenAi ? "openai" : "anthropic"; }

Json toJson(const Chat& c) {
    Json turns = Json::array();
    for (const Turn& t : c.turns) {
        Json pair = Json::array();
        pair.push(t.who);
        pair.push(t.text);
        turns.push(std::move(pair));
    }
    Json j = Json::object();
    j.set("id", c.id);
    j.set("title", c.title);
    j.set("updated", Json(static_cast<double>(c.updated)));
    j.set("server", c.server);
    j.set("protocol", protocolName(c.protocol));
    // Something taken out: Claude's reasoning goes too. It may repeat it, and it's no good after other words.
    Json messages = withoutFileText(withoutPictures(c.messages));
    if (messages.dump() != c.messages.dump()) messages = withoutThinking(messages);
    j.set("messages", std::move(messages));
    if (!c.mark.empty()) j.set("mark", c.mark);
    j.set("turns", std::move(turns));
    return j;
}

bool fromJson(const Json& j, Chat& c) {
    if (!j.isObject() || !j["id"].isString() || j["id"].str().empty() || !j["turns"].isArray()) return false;
    c.id = j["id"].str();
    c.title = j["title"].str();
    c.updated = static_cast<int64_t>(j["updated"].num());
    c.server = j["server"].str();
    c.mark = j["mark"].str();
    c.protocol = j["protocol"].str() == "openai" ? Protocol::OpenAi : Protocol::Anthropic;
    c.messages = j["messages"].isArray() ? j["messages"] : Json::array();
    for (const Json& t : j["turns"].items())
        if (t.isArray() && t.size() == 2 && t[0].isString() && t[1].isString()) c.turns.push_back({t[0].str(), t[1].str()});
    return !c.turns.empty();
}

}  // namespace

void ChatLog::load(const std::string& text) {
    chats_.clear();
    Json j;
    if (!Json::parse(text, j) || !j["chats"].isArray()) return;
    for (const Json& item : j["chats"].items()) {
        Chat c;
        if (fromJson(item, c) && !find(c.id)) chats_.push_back(std::move(c));
    }
    std::stable_sort(chats_.begin(), chats_.end(), [](const Chat& a, const Chat& b) { return a.updated > b.updated; });
    if (chats_.size() > kKeep) chats_.resize(kKeep);
}

std::string ChatLog::dump() const {
    Json list = Json::array();
    for (const Chat& c : chats_) list.push(toJson(c));
    Json j = Json::object();
    j.set("chats", std::move(list));
    return j.dump() + "\n";
}

const Chat* ChatLog::find(const std::string& id) const {
    for (const Chat& c : chats_)
        if (c.id == id) return &c;
    return nullptr;
}

void ChatLog::put(Chat c) {
    std::erase_if(chats_, [&](const Chat& o) { return o.id == c.id; });
    chats_.insert(chats_.begin(), std::move(c));
    if (chats_.size() > kKeep) chats_.resize(kKeep);
}

bool ChatLog::remove(const std::string& id) {
    return std::erase_if(chats_, [&](const Chat& c) { return c.id == id; }) > 0;
}

std::string chatTitle(const std::string& question, size_t most) {
    std::string one;   // one line, single spaces
    for (char ch : question) {
        const bool space = ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t';
        if (space) { if (!one.empty() && one.back() != ' ') one += ' '; }
        else one += ch;
    }
    while (!one.empty() && one.back() == ' ') one.pop_back();
    // Count characters, not bytes: a UTF-8 character starts with a byte that isn't 10xxxxxx.
    size_t chars = 0;
    for (size_t i = 0; i < one.size(); ++i) {
        if ((static_cast<unsigned char>(one[i]) & 0xC0) == 0x80) continue;
        if (chars == most) {
            one.resize(i);
            while (!one.empty() && one.back() == ' ') one.pop_back();
            return one + "…";
        }
        ++chars;
    }
    return one.empty() ? std::string("A chat") : one;
}

std::string newChatId(int64_t now_ms) { return "c" + std::to_string(now_ms); }

Json plainMessages(const std::vector<Turn>& turns) {
    Json out = Json::array();
    std::string role, text;
    const auto flush = [&] {
        if (!role.empty() && !text.empty()) {
            Json m = Json::object();
            m.set("role", role);
            m.set("content", text);
            out.push(std::move(m));
        }
        text.clear();
    };
    for (const Turn& t : turns) {
        if (t.text.empty()) continue;
        const std::string r = t.who == "You" ? "user" : "assistant";
        if (role.empty() && r != "user") continue;   // it starts with a question
        if (r != role) { flush(); role = r; }
        text += text.empty() ? t.text : "\n\n" + t.text;   // (two answers in a row: one)
    }
    flush();
    return out;
}

}  // namespace assistant
