// What it remembers: which notes go with a question (and which don't), the same
// words twice, forgetting the one meant, the limits, and the file it's kept in.
#include "../src/memory.h"

#include <cstdio>
#include <string>

using namespace assistant;

static int failures = 0;
#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

static std::string texts(const std::vector<Memory>& ms) {
    std::string s;
    for (const auto& m : ms) s += (s.empty() ? "" : " | ") + m.text;
    return s;
}

#define GOES(list, question, expected)                                            \
    do {                                                                          \
        const std::string got = texts((list).relevant(question));                 \
        if (got != (expected)) {                                                  \
            std::fprintf(stderr, "%s:%d: %s\n   got: %s\n  want: %s\n", __FILE__, __LINE__, question, got.c_str(), expected); \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

static MemoryList sample() {
    MemoryList l;
    l.add("My sister's birthday is May 3", "2026-12-20");
    l.add("My car is parked on level B2", "2026-12-21");
    l.add("Sam is allergic to peanuts", "2026-12-21");
    l.add("내 차 번호는 12가 3456", "2026-12-22");
    l.add("엄마 생일은 3월 15일", "2026-12-22");
    l.add("The wifi password at the cabin is on the fridge", "2026-12-22");
    return l;
}

static void relevance() {
    const MemoryList l = sample();
    GOES(l, "When is my sister's birthday?", "My sister's birthday is May 3");
    GOES(l, "Where did I park?", "My car is parked on level B2");
    GOES(l, "What can Sam eat? Any allergies?", "Sam is allergic to peanuts");
    GOES(l, "내 차 번호 뭐였지?", "내 차 번호는 12가 3456");
    GOES(l, "엄마 생일이 언제야?", "엄마 생일은 3월 15일");
    GOES(l, "What's the cabin's wifi password?", "The wifi password at the cabin is on the fridge");
    // Nothing in common: nothing goes (not "my", "is", "the", "뭐"…).
    GOES(l, "What's the weather like?", "");
    GOES(l, "Tell me a joke", "");
    GOES(l, "오늘 뭐 해?", "");
    GOES(l, "What is my name?", "");
    // Several: the most words in common first.
    MemoryList two;
    two.add("Sam's birthday is June 1", "2026-12-20");
    two.add("Sam likes green tea", "2026-12-20");
    GOES(two, "When is Sam's birthday?", "Sam's birthday is June 1 | Sam likes green tea");
    // At most five.
    MemoryList many;
    for (int i = 0; i < 9; ++i) many.add("Project apollo note " + std::to_string(i), "2026-12-22");
    CHECK(many.relevant("what about project apollo").size() == 5);
    CHECK(many.relevant("what about project apollo").front().text == "Project apollo note 8");   // (the newest)
}

static void keeping() {
    MemoryList l;
    const int a = l.add("My locker is 42", "2026-12-22");
    CHECK(a > 0);
    CHECK(l.add("My locker is 42", "2026-12-23") == a);         // the same again: the one there
    CHECK(l.add("my locker is 42.", "2026-12-23") == a);        // (as said another time)
    CHECK(l.all().size() == 1);
    CHECK(l.add("", "2026-12-22") == 0);
    CHECK(l.add(std::string(kMaxMemoryBytes + 1, 'x'), "2026-12-22") == 0);
    const int b = l.add("Gate code is 1234", "2026-12-22");
    CHECK(b > a);
    // Forgetting the one meant.
    CHECK(l.best("my locker") && l.best("my locker")->id == a);
    CHECK(l.best("the gate code") && l.best("the gate code")->id == b);
    CHECK(!l.best("my passport"));
    CHECK(l.remove(a));
    CHECK(!l.remove(a));
    CHECK(l.all().size() == 1);
    // Full.
    MemoryList full;
    for (size_t i = 0; i < kMaxMemories; ++i) CHECK(full.add("thing number " + std::to_string(i), "2026-12-22") > 0);
    CHECK(full.add("one more thing", "2026-12-22") == 0);
}

static void file() {
    MemoryList l = sample();
    l.remove(2);
    const std::string kept = l.toJson().dump();
    Json j;
    CHECK(Json::parse(kept, j));
    MemoryList back = MemoryList::fromJson(j);
    CHECK(texts(back.all()) == texts(l.all()));
    CHECK(back.all().front().added == "2026-12-20");
    // New ones get new numbers, not a forgotten one's.
    const int id = back.add("Something new", "2026-12-23");
    for (const auto& m : l.all()) CHECK(m.id != id);
    CHECK(id > 6);
    // A damaged file: what can be read is kept, the rest left out.
    Json bad;
    CHECK(Json::parse(R"({"memories":[{"id":3,"text":"ok"},{"id":0,"text":"no id"},{"id":3,"text":"same id"},{"id":4},"x"]})", bad));
    CHECK(texts(MemoryList::fromJson(bad).all()) == "ok");
    CHECK(MemoryList::fromJson(Json()).all().empty());
}

static void note() {
    CHECK(memoryNote({}).empty());
    const std::string n = memoryNote({{1, "My sister's birthday is May 3", "2026-12-20"}});
    CHECK(n.find("remember") != std::string::npos);
    CHECK(n.find("- My sister's birthday is May 3 (2026-12-20)") != std::string::npos);
}

int main() {
    relevance();
    keeping();
    file();
    note();
    if (failures) return 1;
    std::puts("memory: all passed");
    return 0;
}
