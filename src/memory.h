#pragma once
// What the person asked the Assistant to remember ("remember my sister's birthday
// is May 3", "내 차는 B2에 있어 기억해 줘"), kept in its private folder
// (memories.json) and nowhere else. Only what they say to remember is kept: the
// AI can't add to it.
//
// When they ask something, the ones that share words with the question go with
// it to the AI (relevant()), never the whole list. "Forget …" and the Chats
// panel's Delete take one away.

#include "json.h"

#include <optional>
#include <string>
#include <vector>

namespace assistant {

struct Memory {
    int         id = 0;
    std::string text;    // as it was said: "My sister's birthday is May 3"
    std::string added;   // YYYY-MM-DD
};

inline constexpr size_t kMaxMemories = 200;
inline constexpr size_t kMaxMemoryBytes = 300;

// The list, in the order they were added. Pure: the store-backed calls below use it.
class MemoryList {
public:
    [[nodiscard]] const std::vector<Memory>& all() const { return items_; }
    // Adds it (the same words again: the one there). Its id, or 0 if it's too long,
    // empty, or the list is full.
    int add(const std::string& text, const std::string& today);
    bool remove(int id);
    void clear() { items_.clear(); }
    // The ones that share words with the question, best first, at most `most`.
    [[nodiscard]] std::vector<Memory> relevant(const std::string& question, size_t most = 5) const;
    // The one "forget my parking spot" means: the most words in common, or none.
    [[nodiscard]] std::optional<Memory> best(const std::string& about) const;

    [[nodiscard]] Json toJson() const;
    static MemoryList fromJson(const Json& j);

private:
    std::vector<Memory> items_;
    int next_ = 1;
};

// The words a text is matched by: lower case, without "the", "my", "is", "뭐", "는"…
std::vector<std::string> memoryWords(const std::string& text);

// The app's list, from the private folder (loaded on first use). Thread-safe:
// the worker thread adds and forgets, the window shows and deletes.
std::vector<Memory> memories();
std::vector<Memory> relevantMemories(const std::string& question);
int rememberThis(const std::string& text);        // 0: not kept (see MemoryList::add)
std::optional<Memory> forgetAbout(const std::string& about);
bool forgetMemory(int id);
size_t forgetAll();
bool memoriesSaved();   // the last change reached the disk

// What goes with a question to the AI: "" when nothing is relevant.
std::string memoryNote(const std::vector<Memory>& relevant);

}  // namespace assistant
