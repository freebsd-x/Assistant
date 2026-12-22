#include "memory.h"

#include "store.h"

#include <algorithm>
#include <ctime>
#include <mutex>
#include <set>

namespace assistant {

namespace {

bool asciiWord(const std::string& w) {
    return std::all_of(w.begin(), w.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

// A Korean word without its particle: "차는" → "차", "생일이야" → "생일".
std::string withoutParticle(std::string w) {
    static const char* kParticles[] = {"에서는", "이라고", "이에요", "에게", "에서", "으로", "라고", "이야", "예요", "하고",
                                       "은", "는", "이", "가", "을", "를", "에", "의", "도", "로", "야", "랑", "와", "과"};
    for (const char* p : kParticles) {
        const std::string s = p;
        if (w.size() >= s.size() + 3 && w.compare(w.size() - s.size(), s.size(), s) == 0) return w.substr(0, w.size() - s.size());
    }
    return w;
}

bool sameWord(const std::string& a, const std::string& b) {
    if (a == b) return true;
    const bool ascii = asciiWord(a) && asciiWord(b);
    // "park" and "parked", "birthday" and "birthdays"; "생일" and "생일날"
    const size_t stem = ascii ? 4 : 6;   // (a Hangul syllable is 3 bytes)
    return a.size() >= stem && b.size() >= stem && a.compare(0, stem, b, 0, stem) == 0;
}

size_t inCommon(const std::vector<std::string>& asked, const std::vector<std::string>& kept) {
    size_t n = 0;
    for (const auto& w : asked)
        if (std::any_of(kept.begin(), kept.end(), [&](const std::string& k) { return sameWord(w, k); })) ++n;
    return n;
}

std::string squash(const std::string& s) {   // for "the same words again"
    std::string out;
    for (const auto& w : memoryWords(s)) out += w + " ";
    return out;
}

}  // namespace

std::vector<std::string> memoryWords(const std::string& text) {
    static const std::set<std::string> kSkip = {
        "the", "a", "an", "is", "are", "was", "were", "be", "my", "me", "i", "i'm", "im", "you", "your", "what", "when",
        "where", "who", "whom", "how", "why", "which", "do", "does", "did", "of", "to", "in", "on", "at", "for", "and",
        "or", "it", "its", "that", "this", "there", "these", "those", "can", "could", "would", "will", "please", "about",
        "tell", "remember", "know", "have", "has", "had", "am", "with", "from", "by", "as", "so", "again", "now", "forget",
        "뭐", "뭐야", "뭐지", "뭐였지", "언제", "언제야", "언제지", "어디", "어디야", "어디지", "누구", "누구야", "내", "나", "제",
        "저", "알려줘", "알려", "있어", "있어요", "있지", "기억해", "기억", "줘", "해줘", "그", "이", "그거", "거", "것"};
    std::vector<std::string> words;
    std::string w;
    const auto flush = [&] {
        if (w.size() >= 2 && w.compare(w.size() - 2, 2, "'s") == 0) w.resize(w.size() - 2);
        w.erase(std::remove(w.begin(), w.end(), '\''), w.end());
        if (!asciiWord(w)) w = withoutParticle(w);
        if (!w.empty() && !kSkip.count(w)) words.push_back(w);
        w.clear();
    };
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (text.compare(i, 3, "’") == 0) { w += '\''; i += 2; continue; }
        const auto u = static_cast<unsigned char>(c);
        if (u >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '\'') { w += c; continue; }
        if (c >= 'A' && c <= 'Z') { w += static_cast<char>(c - 'A' + 'a'); continue; }
        flush();
    }
    flush();
    return words;
}

int MemoryList::add(const std::string& text, const std::string& today) {
    if (text.empty() || text.size() > kMaxMemoryBytes) return 0;
    const std::string same = squash(text);
    for (const Memory& m : items_)
        if (m.text == text || (!same.empty() && squash(m.text) == same)) return m.id;
    if (items_.size() >= kMaxMemories) return 0;
    items_.push_back({next_++, text, today});
    return items_.back().id;
}

bool MemoryList::remove(int id) {
    const auto it = std::find_if(items_.begin(), items_.end(), [id](const Memory& m) { return m.id == id; });
    if (it == items_.end()) return false;
    items_.erase(it);
    return true;
}

std::vector<Memory> MemoryList::relevant(const std::string& question, size_t most) const {
    const auto asked = memoryWords(question);
    std::vector<std::pair<size_t, const Memory*>> scored;
    for (const Memory& m : items_)
        if (const size_t n = inCommon(asked, memoryWords(m.text))) scored.push_back({n, &m});
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : a.second->id > b.second->id;   // (then the newest)
    });
    std::vector<Memory> out;
    for (size_t i = 0; i < scored.size() && i < most; ++i) out.push_back(*scored[i].second);
    return out;
}

std::optional<Memory> MemoryList::best(const std::string& about) const {
    const auto r = relevant(about, 1);
    if (r.empty()) return std::nullopt;
    return r.front();
}

Json MemoryList::toJson() const {
    Json list = Json::array();
    for (const Memory& m : items_) {
        Json o = Json::object();
        o.set("id", m.id);
        o.set("text", m.text);
        o.set("added", m.added);
        list.push(std::move(o));
    }
    Json j = Json::object();
    j.set("memories", std::move(list));
    return j;
}

MemoryList MemoryList::fromJson(const Json& j) {
    MemoryList l;
    const Json& list = j["memories"];
    for (size_t i = 0; i < list.size(); ++i) {
        const Json& o = list[i];
        const int id = static_cast<int>(o["id"].num(0));
        const std::string& text = o["text"].str();
        if (id <= 0 || text.empty() || text.size() > kMaxMemoryBytes || l.items_.size() >= kMaxMemories) continue;
        if (std::any_of(l.items_.begin(), l.items_.end(), [id](const Memory& m) { return m.id == id; })) continue;
        l.items_.push_back({id, text, o["added"].str()});
        l.next_ = std::max(l.next_, id + 1);
    }
    return l;
}

// ── The app's list, in the private folder ────────────────────────────────────

namespace {

std::mutex g_m;
MemoryList g_list;
bool g_loaded = false;
bool g_saved = true;

MemoryList& loaded() {   // (with g_m held)
    if (!g_loaded) {
        g_loaded = true;
        std::string text;
        Json j;
        if (storeRead("memories.json", text) && Json::parse(text, j)) g_list = MemoryList::fromJson(j);
    }
    return g_list;
}

void save() {   // (with g_m held)
    g_saved = storeWrite("memories.json", g_list.toJson().dump() + "\n");
}

std::string today() {
    const std::time_t now = std::time(nullptr);
    struct tm lt{};
    localtime_r(&now, &lt);
    char b[16];
    std::strftime(b, sizeof(b), "%Y-%m-%d", &lt);
    return b;
}

}  // namespace

std::vector<Memory> memories() {
    std::lock_guard l(g_m);
    return loaded().all();
}

std::vector<Memory> relevantMemories(const std::string& question) {
    std::lock_guard l(g_m);
    return loaded().relevant(question);
}

int rememberThis(const std::string& text) {
    std::lock_guard l(g_m);
    const size_t had = loaded().all().size();
    const int id = g_list.add(text, today());
    if (id && g_list.all().size() != had) save();
    return id;
}

std::optional<Memory> forgetAbout(const std::string& about) {
    std::lock_guard l(g_m);
    auto m = loaded().best(about);
    if (m && g_list.remove(m->id)) save();
    return m;
}

bool forgetMemory(int id) {
    std::lock_guard l(g_m);
    if (!loaded().remove(id)) return false;
    save();
    return true;
}

size_t forgetAll() {
    std::lock_guard l(g_m);
    const size_t n = loaded().all().size();
    g_list.clear();
    save();
    return n;
}

bool memoriesSaved() {
    std::lock_guard l(g_m);
    return g_saved;
}

std::string memoryNote(const std::vector<Memory>& relevant) {
    if (relevant.empty()) return "";
    std::string note = "(The person asked you earlier to remember these; use them if they help:";
    for (const Memory& m : relevant) note += "\n- " + m.text + (m.added.empty() ? "" : " (" + m.added + ")");
    return note + ")";
}

}  // namespace assistant
