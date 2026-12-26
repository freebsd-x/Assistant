#include "speech.h"

#include "http.h"
#include "json.h"
#include "shared/aside.h"

#include <xkit/translator.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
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

std::vector<std::string> sentencesOf(const std::string& text, size_t part_chars) {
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
    return sentences;
}

std::vector<std::string> speechParts(const std::string& text, size_t part_chars) {
    const std::vector<std::string> sentences = sentencesOf(text, part_chars);
    std::vector<std::string> parts;
    for (size_t i = 0; i < sentences.size(); ++i) {
        if (parts.size() < 2 || parts.back().size() + 1 + sentences[i].size() > part_chars)
            parts.push_back(sentences[i]);   // the first sentence goes alone
        else
            parts.back() += " " + sentences[i];
    }
    return parts;
}

// ── An answer as it's written ─────────────────────────────────────────────────

std::vector<std::string> SpeechStream::add(const std::string& more) {
    raw_ += more;
    return take(false);
}

std::vector<std::string> SpeechStream::end() { return take(true); }

std::vector<std::string> SpeechStream::take(bool all) {
    std::string ready = raw_;
    if (!all) {
        // Whole lines; of the line being written, only its finished sentences.
        const size_t nl = raw_.rfind('\n');
        const std::string lines = nl == std::string::npos ? std::string() : raw_.substr(0, nl + 1);
        const std::string line = nl == std::string::npos ? raw_ : raw_.substr(nl + 1);
        size_t fences = 0;
        for (size_t at = 0; at < lines.size();) {
            size_t e = lines.find('\n', at);
            if (e == std::string::npos) e = lines.size();
            if (trimmed(lines.substr(at, e - at)).starts_with("```")) ++fences;
            at = e + 1;
        }
        size_t cut = 0;
        // (in a code block, or a fence being written: nothing of this line yet)
        if (fences % 2 == 0 && !trimmed(line).starts_with("`"))
            for (size_t i = 0; i + 1 < line.size(); ++i) {
                const char c = line[i];
                if ((c == '.' || c == '!' || c == '?') && line[i + 1] == ' ') cut = i + 1;
                else if (startsWith(line, i, "。")) cut = i + 3;
            }
        ready = lines + line.substr(0, cut);
    }
    const std::string text = speakable(ready, std::string::npos);
    if (text.size() <= said_) return {};
    const std::string fresh = text.substr(said_);
    said_ = text.size();
    std::vector<std::string> out;
    for (std::string& sentence : sentencesOf(fresh, part_)) {
        if (given_ + sentence.size() > max_) { given_ = max_; break; }   // enough said
        given_ += sentence.size() + 1;
        out.push_back(std::move(sentence));
    }
    return out;
}

std::vector<int16_t> samplesFrom(const std::string& body) {
    std::vector<int16_t> out(body.size() / 4 * 2);   // whole left-right pairs
    for (size_t i = 0; i < out.size(); ++i) {
        const auto lo = static_cast<uint8_t>(body[2 * i]), hi = static_cast<uint8_t>(body[2 * i + 1]);
        out[i] = static_cast<int16_t>(static_cast<uint16_t>(lo | (hi << 8)));
    }
    return out;
}

std::vector<int16_t> listenCue() {
    std::vector<int16_t> out;
    const double notes[] = {660.0, 880.0};   // E5, A5
    const int each = kRate * 11 / 100;      // 110 ms a note
    for (double f : notes) {
        for (int i = 0; i < each; ++i) {
            const double t = static_cast<double>(i) / kRate;
            // Soft at both ends (no click), a quarter of full loudness.
            const double env = std::sin(M_PI * static_cast<double>(i) / each);
            const auto v = static_cast<int16_t>(0.25 * 32767.0 * env * std::sin(2.0 * M_PI * f * t));
            out.push_back(v);
            out.push_back(v);
        }
    }
    return out;
}

const char* defaultVoiceServer() { return "http://127.0.0.1:5124/v1"; }

void Speaker::setOutput(Play play, Stop stop) {
    play_ = std::move(play);
    stop_ = std::move(stop);
}

struct Speaker::Utterance {
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::string> sentences;   // to say, in order
    bool finished = false;               // no more will come
    std::atomic<bool> cancelled{false};
};

void Speaker::stop() {
    if (utterance_) {
        {
            std::lock_guard l(utterance_->m);
            utterance_->cancelled = true;
        }
        utterance_->cv.notify_all();
        utterance_.reset();
    }
    speaking_->store(false);
    if (stop_) stop_();
}

void Speaker::start(const Url& server, Problem problem, Done done) {
    stop();
    auto u = std::make_shared<Utterance>();
    utterance_ = u;
    stream_ = SpeechStream();
    const uint64_t turn = ++*turn_;
    speaking_->store(true);
    fbx::aside([server, u, problem = std::move(problem), done = std::move(done), play = play_,
                speaking = speaking_, turns = turn_, turn] {
        using Clock = std::chrono::steady_clock;
        constexpr size_t kPart = 240;
        auto ends = Clock::now();   // when what's playing ends
        const auto waitUntil = [&](Clock::time_point t) {
            while (!u->cancelled && Clock::now() < t)
                std::this_thread::sleep_for(std::min<Clock::duration>(t - Clock::now(), std::chrono::milliseconds(50)));
        };
        for (bool first = true;; first = false) {
            std::string part;
            {
                std::unique_lock l(u->m);
                u->cv.wait(l, [&] { return u->cancelled || u->finished || !u->sentences.empty(); });
                if (u->cancelled || u->sentences.empty()) break;   // stopped, or all said
                part = std::move(u->sentences.front());
                u->sentences.pop_front();
                // After the first sentence, what's ready goes together.
                while (!first && !u->sentences.empty() && part.size() + 1 + u->sentences.front().size() <= kPart) {
                    part += " " + u->sentences.front();
                    u->sentences.pop_front();
                }
            }
            Json body = Json::object();
            body.set("text", part);
            const HttpResult r = postJson(server, "/speak", {"Content-Type: application/json"}, body.dump(), u->cancelled);
            if (u->cancelled) break;
            if (r.status != 200) {
                if (problem)
                    problem(r.status == 0 ? fbx::xkit::trf("Couldn't read the answer aloud: the voice helper isn't answering ({0}). The Assistant's README says how to start it.",
                                                                  {r.error.empty() ? fbx::xkit::tr("no reply") : r.error})
                                          : describeHttpError(r, fbx::xkit::tr("The voice helper")));
                break;
            }
            std::vector<int16_t> samples = samplesFrom(r.body);
            if (samples.empty()) continue;
            const auto length = std::chrono::microseconds(static_cast<int64_t>(samples.size() / 2) * 1000000 / kRate);
            waitUntil(ends);                  // the part before has been said
            if (u->cancelled) break;
            play(std::move(samples), [u] { return !u->cancelled.load(); });
            ends = Clock::now() + length;
        }
        waitUntil(ends);
        if (turns->load() == turn) speaking->store(false);
        if (done) done();
    });
}

bool Speaker::started() const {
    if (!utterance_) return false;
    std::lock_guard l(utterance_->m);
    return !utterance_->finished;
}

void Speaker::add(const std::string& words) {
    if (!started()) return;
    std::vector<std::string> ready = stream_.add(words);
    if (ready.empty()) return;
    {
        std::lock_guard l(utterance_->m);
        for (std::string& s : ready) utterance_->sentences.push_back(std::move(s));
    }
    utterance_->cv.notify_all();
}

void Speaker::finish() {
    if (!started()) return;
    std::vector<std::string> rest = stream_.end();
    {
        std::lock_guard l(utterance_->m);
        for (std::string& s : rest) utterance_->sentences.push_back(std::move(s));
        utterance_->finished = true;
    }
    utterance_->cv.notify_all();
}

void Speaker::say(const Url& server, const std::string& answer, Problem problem, Done done) {
    start(server, std::move(problem), std::move(done));
    add(answer);
    finish();
}

}  // namespace assistant
