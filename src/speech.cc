#include "speech.h"

#include "http.h"
#include "json.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <thread>

namespace assistant {

namespace {

constexpr int kRate = 44100;

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string trimmed(std::string s) {
    size_t a = 0, b = s.size();
    while (a < b && isSpace(s[a])) ++a;
    while (b > a && isSpace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

bool startsWith(const std::string& s, size_t at, const char* what) {
    return s.compare(at, std::strlen(what), what) == 0;
}

// A line's own words: no list mark, heading or quote mark, links as their text,
// web addresses and emphasis marks gone.
std::string lineWords(std::string line) {
    line = trimmed(line);
    size_t i = 0;
    while (i < line.size() && (line[i] == '#' || line[i] == '>')) ++i;
    if (i + 1 < line.size() && (line[i] == '-' || line[i] == '*' || line[i] == '+') && line[i + 1] == ' ') i += 2;
    else {
        size_t d = i;
        while (d < line.size() && line[d] >= '0' && line[d] <= '9') ++d;
        if (d > i && d + 1 < line.size() && (line[d] == '.' || line[d] == ')') && line[d + 1] == ' ') i = d + 2;
    }
    line = trimmed(line.substr(i));

    std::string out;
    for (size_t k = 0; k < line.size();) {
        const char c = line[k];
        if (c == '!' && k + 1 < line.size() && line[k + 1] == '[') { ++k; continue; }   // an image: its words
        if (c == '[') {                                     // [text](address): the text
            const size_t close = line.find(']', k);
            if (close != std::string::npos && close + 1 < line.size() && line[close + 1] == '(') {
                const size_t end = line.find(')', close);
                if (end != std::string::npos) {
                    out += line.substr(k + 1, close - k - 1);
                    k = end + 1;
                    continue;
                }
            }
        }
        if (startsWith(line, k, "http://") || startsWith(line, k, "https://")) {
            size_t end = k;
            while (end < line.size() && !isSpace(line[end])) ++end;
            // The full stop (or comma, bracket) after an address is the sentence's.
            while (end > k && std::strchr(".,;:!?)", line[end - 1])) --end;
            k = end;
            if (k < line.size() && !isSpace(line[k]))
                while (!out.empty() && out.back() == ' ') out.pop_back();
            continue;
        }
        if (c == '|') {                                     // a table's cells, one after another
            while (!out.empty() && out.back() == ' ') out.pop_back();
            if (!out.empty()) out += ", ";
            for (++k; k < line.size() && line[k] == ' ';) ++k;
            continue;
        }
        if (c == '*' || c == '`' || c == '~') {
            ++k;
            continue;
        }
        out += c;
        ++k;
    }
    out = trimmed(out);
    while (!out.empty() && (out.front() == ',' || out.front() == ' ')) out.erase(0, 1);
    while (!out.empty() && (out.back() == ',' || out.back() == ' ')) out.pop_back();
    // Nothing to say in it ("---", ":--|--:")?
    if (std::none_of(out.begin(), out.end(), [](char ch) {
            return (static_cast<unsigned char>(ch) & 0x80) || std::isalnum(static_cast<unsigned char>(ch));
        }))
        return "";
    return out;
}

bool endsSentence(const std::string& s) {
    if (s.empty()) return false;
    const char c = s.back();
    return c == '.' || c == '!' || c == '?' || c == ':' || c == ';' || s.ends_with("。");
}

// Where a sentence ends: after . ! ? (or 。) followed by a space, or the end.
size_t sentenceEnd(const std::string& s, size_t from) {
    for (size_t i = from; i < s.size(); ++i) {
        const char c = s[i];
        if ((c == '.' || c == '!' || c == '?') && (i + 1 == s.size() || s[i + 1] == ' ')) return i + 1;
        if (startsWith(s, i, "。")) return i + 3;
    }
    return s.size();
}

// The start of the UTF-8 character `at` is in.
size_t charStart(const std::string& s, size_t at) {
    while (at > 0 && at < s.size() && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) --at;
    return at;
}

}  // namespace

std::string speakable(const std::string& answer, size_t max_chars) {
    std::string out;
    bool in_code = false;
    size_t start = 0;
    while (start <= answer.size()) {
        size_t nl = answer.find('\n', start);
        if (nl == std::string::npos) nl = answer.size();
        const std::string raw = answer.substr(start, nl - start);
        start = nl + 1;
        if (trimmed(raw).starts_with("```")) { in_code = !in_code; continue; }
        if (in_code) continue;
        std::string words = lineWords(raw);
        if (words.empty()) continue;
        if (!endsSentence(words)) words += '.';
        if (!out.empty()) out += ' ';
        out += words;
    }
    // One space between words.
    std::string tidy;
    for (char c : out) {
        if (isSpace(c)) { if (!tidy.empty() && tidy.back() != ' ') tidy += ' '; }
        else tidy += c;
    }
    tidy = trimmed(tidy);
    if (tidy.size() <= max_chars) return tidy;
    // Whole sentences, if a few fit; else whole words.
    size_t cut = 0;
    for (size_t e = sentenceEnd(tidy, 0); e <= max_chars && e < tidy.size(); e = sentenceEnd(tidy, e)) cut = e;
    if (cut == 0) {
        cut = tidy.rfind(' ', max_chars);
        if (cut == std::string::npos || cut == 0) cut = charStart(tidy, max_chars);
    }
    return trimmed(tidy.substr(0, cut));
}

std::vector<std::string> speechParts(const std::string& text, size_t part_chars) {
    std::vector<std::string> sentences;
    for (size_t at = 0; at < text.size();) {
        const size_t end = sentenceEnd(text, at);
        std::string s = trimmed(text.substr(at, end - at));
        at = end;
        // Too long to say in one go: at a comma, else a space, else anywhere.
        while (s.size() > part_chars) {
            size_t cut = s.rfind(", ", part_chars);
            if (cut != std::string::npos && cut > part_chars / 3) cut += 1;
            else {
                cut = s.rfind(' ', part_chars);
                if (cut == std::string::npos || cut < part_chars / 3) cut = charStart(s, part_chars);
            }
            sentences.push_back(trimmed(s.substr(0, cut)));
            s = trimmed(s.substr(cut));
        }
        if (!s.empty()) sentences.push_back(std::move(s));
    }
    std::vector<std::string> parts;
    for (size_t i = 0; i < sentences.size(); ++i) {
        if (parts.size() < 2 || parts.back().size() + 1 + sentences[i].size() > part_chars)
            parts.push_back(sentences[i]);   // the first sentence goes alone
        else
            parts.back() += " " + sentences[i];
    }
    return parts;
}

std::vector<int16_t> samplesFrom(const std::string& body) {
    std::vector<int16_t> out(body.size() / 4 * 2);   // whole left-right pairs
    for (size_t i = 0; i < out.size(); ++i) {
        const auto lo = static_cast<uint8_t>(body[2 * i]), hi = static_cast<uint8_t>(body[2 * i + 1]);
        out[i] = static_cast<int16_t>(static_cast<uint16_t>(lo | (hi << 8)));
    }
    return out;
}

const char* defaultVoiceServer() { return "http://127.0.0.1:5124/v1"; }

void Speaker::setOutput(Play play, Stop stop) {
    play_ = std::move(play);
    stop_ = std::move(stop);
}

void Speaker::stop() {
    cancelled_->store(true);
    speaking_->store(false);
    if (stop_) stop_();
}

void Speaker::say(const Url& server, const std::string& answer, Problem problem, Done done) {
    stop();
    std::vector<std::string> parts = speechParts(speakable(answer));
    if (parts.empty() || !play_) {
        if (done) done();
        return;
    }
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    cancelled_ = cancelled;
    const uint64_t turn = ++*turn_;
    speaking_->store(true);
    std::thread([server, parts = std::move(parts), problem = std::move(problem), done = std::move(done), play = play_,
                 cancelled, speaking = speaking_, turns = turn_, turn] {
        using Clock = std::chrono::steady_clock;
        auto ends = Clock::now();   // when what's playing ends
        const auto waitUntil = [&](Clock::time_point t) {
            while (!*cancelled && Clock::now() < t)
                std::this_thread::sleep_for(std::min<Clock::duration>(t - Clock::now(), std::chrono::milliseconds(50)));
        };
        for (const std::string& part : parts) {
            if (*cancelled) break;
            Json body = Json::object();
            body.set("text", part);
            const HttpResult r = postJson(server, "/speak", {"Content-Type: application/json"}, body.dump(), *cancelled);
            if (*cancelled) break;
            if (r.status != 200) {
                if (problem)
                    problem(r.status == 0 ? "Couldn't read the answer aloud: the voice helper isn't answering ("
                                                + (r.error.empty() ? std::string("no reply") : r.error)
                                                + "). The Assistant's README says how to start it."
                                          : describeHttpError(r, "The voice helper"));
                break;
            }
            std::vector<int16_t> samples = samplesFrom(r.body);
            if (samples.empty()) continue;
            const auto length = std::chrono::microseconds(static_cast<int64_t>(samples.size() / 2) * 1000000 / kRate);
            waitUntil(ends);                  // the part before has been said
            if (*cancelled) break;
            play(std::move(samples), [cancelled] { return !cancelled->load(); });
            ends = Clock::now() + length;
        }
        waitUntil(ends);
        if (turns->load() == turn) speaking->store(false);
        if (done) done();
    }).detach();
}

}  // namespace assistant
