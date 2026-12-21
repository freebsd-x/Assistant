// Spoken answers: what of an answer is said, in which parts, and the sound read
// back. (Speaking itself needs the voice helper: the e2e test assistant-speak.)
#include "../src/servers.h"
#include "../src/speech.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace assistant;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static void words() {
    CHECK(speakable("It's **sunny**, 21 °C.") == "It's sunny, 21 °C.");
    // Lines end in a pause; list marks, headings and quote marks aren't said.
    CHECK(speakable("# Today\n- Lunch at 12:30\n- Gym\n> note") == "Today. Lunch at 12:30. Gym. note.");
    CHECK(speakable("1. First\n2) Second") == "First. Second.");
    // A link is its words; an address isn't said; nor is code.
    CHECK(speakable("See [the forecast](https://example.com/w) or https://example.com.") == "See the forecast or.");
    CHECK(speakable("It's at https://example.com/a, see?") == "It's at, see?");
    CHECK(speakable("Run this:\n```sh\nrm -rf /tmp/x\n```\nDone.") == "Run this: Done.");
    CHECK(speakable("Use `ls -l`.") == "Use ls -l.");
    // A table's rows, its rule line left out.
    CHECK(speakable("| Day | Max |\n|---|---|\n| Mon | 21 |") == "Day, Max. Mon, 21.");
    CHECK(speakable("타이머를 맞췄어요. 끝나면 알려 드릴게요") == "타이머를 맞췄어요. 끝나면 알려 드릴게요.");
    CHECK(speakable("```\nonly code\n```").empty());
    CHECK(speakable("  \n\n ").empty());
    // Too long: whole sentences that fit; one long sentence, whole words.
    CHECK(speakable("One two. Three four. Five six.", 21) == "One two. Three four.");
    CHECK(speakable("aaaa bbbb cccc dddd", 12) == "aaaa bbbb");
    CHECK(speakable("가나다라마바사", 7) == "가나");   // (whole characters: 3 bytes each)
}

static void parts() {
    const auto p = speechParts("Hi. It's 21 degrees and sunny. Take a hat. Rain on Monday.", 30);
    CHECK(p.size() == 3);
    CHECK(p.size() == 3 && p[0] == "Hi." && p[1] == "It's 21 degrees and sunny." && p[2] == "Take a hat. Rain on Monday.");
    CHECK(speechParts("").empty());
    CHECK(speechParts("No full stop").size() == 1);
    // A sentence too long to say at once: at a comma, else a space.
    const auto q = speechParts("One two three, then the second half of it goes on", 20);
    CHECK(q.size() == 3 && q[0] == "One two three," && q[1] == "then the second half" && q[2] == "of it goes on");
    // (a comma right at the start isn't worth stopping at)
    CHECK(speechParts("Hi, then the second half of it", 20)[0] == "Hi, then the second");
    for (const auto& s : speechParts(std::string(500, 'x'), 240)) CHECK(s.size() <= 240);
    CHECK(speechParts("v1.2 is out. Yes!").size() == 2);   // (a dot in a word doesn't end it)
}

// What's given out as an answer comes in pieces.
static std::string joined(const std::vector<std::string>& v) {
    std::string out;
    for (const auto& x : v) out += (out.empty() ? "" : "|") + x;
    return out;
}

static void streamed() {
    SpeechStream st;
    CHECK(st.add("It's sun").empty());                       // nothing finished yet
    CHECK(st.add("ny today").empty());
    CHECK(joined(st.add(". Take a ")) == "It's sunny today.");
    CHECK(st.add("hat").empty());
    CHECK(joined(st.add("\n- Drink ")) == "Take a hat.");      // the line has ended
    CHECK(joined(st.end()) == "Drink.");                       // (cut off there: what there is)

    // A sentence end inside emphasis or a link waits for the line's words to be right.
    SpeechStream b;
    CHECK(joined(b.add("**Warm**. See [the ")) == "Warm.");
    CHECK(joined(b.add("forecast](https://x.example/a) now.\n")) == "See the forecast now.");

    // A code block isn't said, even arriving a line at a time, nor its fence.
    SpeechStream c;
    CHECK(joined(c.add("Run this:\n``")) == "Run this:");
    CHECK(c.add("`sh\nrm -rf /tmp/x. Then this.\n").empty());
    CHECK(c.add("``").empty());
    CHECK(joined(c.add("`\nDone. ")) == "Done.");
    CHECK(c.end().empty());

    // Korean, ended with 。 or a full stop.
    SpeechStream k;
    CHECK(joined(k.add("타이머를 맞췄어요. 끝나면")) == "타이머를 맞췄어요.");
    CHECK(joined(k.end()) == "끝나면.");

    // The same sentences as the whole answer at once, piece by piece.
    const std::string answer = "# Today\n- Lunch at 12:30, with Sam.\n- Gym!\nIs that all? Yes. See https://example.com.";
    SpeechStream w;
    std::vector<std::string> got;
    for (char ch : answer) for (auto& x : w.add(std::string(1, ch))) got.push_back(x);
    for (auto& x : w.end()) got.push_back(x);
    CHECK(joined(got) == joined(sentencesOf(speakable(answer))));

    // No more than max_chars in all.
    SpeechStream m(20);
    CHECK(joined(m.add("One two three. Four five six. Seven. ")) == "One two three.");
    CHECK(m.add("More words. ").empty());
    CHECK(m.end().empty());
}

static void sound() {
    const std::string body("\x01\x00\xff\xff\x00\x80\xff\x7f\x05", 9);   // two pairs and a stray byte
    const auto s = samplesFrom(body);
    CHECK(s.size() == 4 && s[0] == 1 && s[1] == -1 && s[2] == -32768 && s[3] == 32767);
    CHECK(samplesFrom("abc").empty());
    Url u;
    std::string why;
    CHECK(parseUrl(defaultVoiceServer(), u, why) && !u.https && u.host == "127.0.0.1" && u.port == 5124 && u.path == "/v1");
}

static void kept() {
    Settings s;
    CHECK(s.speak == "off");
    CHECK(s.toJson().dump().find("speak") == std::string::npos);   // off isn't written
    s.speak = "voice";
    s.voice_server = "http://127.0.0.1:6000/v1";
    const Settings back = Settings::fromJson(s.toJson());
    CHECK(back.speak == "voice" && back.voice_server == "http://127.0.0.1:6000/v1");
    Json j;
    CHECK(Json::parse(R"({"speak": "loudly"})", j) && Settings::fromJson(j).speak == "off");
    // Listening for more after a spoken answer: on unless turned off (and only off is written).
    CHECK(Settings{}.follow_up && Settings{}.toJson().dump().find("follow_up") == std::string::npos);
    s.follow_up = false;
    CHECK(!Settings::fromJson(s.toJson()).follow_up);
    CHECK(Json::parse(R"({"follow_up": "no"})", j) && Settings::fromJson(j).follow_up);
}

// The sound before listening for more: short, soft, and starts and ends quiet (no click).
static void cue() {
    const auto c = listenCue();
    CHECK(c.size() % 2 == 0);
    const double secs = static_cast<double>(c.size() / 2) / 44100.0;
    CHECK(secs > 0.15 && secs < 0.35);
    int peak = 0;
    for (int16_t v : c) peak = std::max(peak, std::abs(static_cast<int>(v)));
    CHECK(peak > 3000 && peak <= 32767 / 4 + 1);
    CHECK(std::abs(c.front()) < 50 && std::abs(c.back()) < 300);
}

int main() {
    cue();
    words();
    parts();
    streamed();
    sound();
    kept();
    if (g_failed) { std::fprintf(stderr, "%d failed\n", g_failed); return 1; }
    std::puts("all passed");
    return 0;
}
