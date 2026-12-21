#pragma once
// Spoken answers: the words of an answer are read aloud by the voice helper on
// this computer (tools/freebsdx-voice, which runs Piper: a separate program, so
// nothing of it is in the Assistant). The helper is sent the text a few
// sentences at a time and sends back the sound, which the desktop plays.
//
// The answer is read as it's written: each sentence once it's complete, the
// first on its own, so speaking starts about a second after the first sentence;
// the next part is made while one plays.

#include "servers.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace assistant {

// An answer as words to say: no code blocks, no markdown marks or web addresses,
// a link's text without its address, a pause at the end of each line. At most
// `max_chars` (whole sentences, when they fit).
std::string speakable(const std::string& answer, size_t max_chars = 1500);

// `text` (speakable) in the parts it's said in: the first sentence alone, then
// sentences together up to about `part_chars` each. A sentence longer than that
// is split where it has a comma or a space.
std::vector<std::string> speechParts(const std::string& text, size_t part_chars = 240);

// `text` (speakable) as sentences, each at most `part_chars` (a longer one is
// split where it has a comma or a space).
std::vector<std::string> sentencesOf(const std::string& text, size_t part_chars = 240);

// An answer's words as they're written: add() gives the sentences that are
// complete so far, end() the rest. A line still being written waits for its end
// (or a sentence's end in it), and a code block for its closing fence. At most
// `max_chars` in all, as speakable().
class SpeechStream {
public:
    explicit SpeechStream(size_t max_chars = 1500, size_t part_chars = 240)
        : max_(max_chars), part_(part_chars) {}
    std::vector<std::string> add(const std::string& more);
    std::vector<std::string> end();

private:
    std::vector<std::string> take(bool all);
    std::string raw_;
    size_t said_ = 0;      // bytes of speakable(raw_) gone through
    size_t given_ = 0;     // characters given out as sentences (up to max_)
    size_t max_, part_;
};

// The helper's answer (44.1 kHz, 16-bit little-endian, stereo) as samples.
std::vector<int16_t> samplesFrom(const std::string& body);

// The sound before it listens for more after an answer (44.1 kHz stereo): two
// short soft notes going up, about a quarter of a second.
std::vector<int16_t> listenCue();

// "http://127.0.0.1:5124/v1": where the voice helper is, unless the settings say.
const char* defaultVoiceServer();

class Speaker {
public:
    // Plays a sound (44.1 kHz stereo), and stops the one playing. Called on a
    // worker thread: they post to the UI thread themselves, and there `still()`
    // says whether to play it after all (stop() may have come in between).
    using Play = std::function<void(std::vector<int16_t>, std::function<bool()> still)>;
    using Stop = std::function<void()>;
    // What went wrong (for the person to read), and that it has finished
    // (said all, stopped, or gave up). Both on a worker thread.
    using Problem = std::function<void(const std::string&)>;
    using Done = std::function<void()>;

    void setOutput(Play play, Stop stop);

    // An answer read as it's written: start(), then add() its words as they
    // come, then finish() when it's all there. What was being said stops first.
    // All on the UI thread, as stop() is.
    void start(const Url& server, Problem problem, Done done);
    void add(const std::string& words);
    void finish();
    // The whole answer at once.
    void say(const Url& server, const std::string& answer, Problem problem, Done done);
    // Stops speaking at once.
    void stop();
    // Between start() and the end of what's said (or stop()).
    [[nodiscard]] bool speaking() const { return speaking_->load(); }
    // Between start() and finish() (or stop()): words may still be added.
    [[nodiscard]] bool started() const;

    struct Utterance;   // what one answer has to say, shared with its worker

private:
    Play play_;
    Stop stop_;
    std::shared_ptr<Utterance> utterance_;
    SpeechStream stream_;
    std::shared_ptr<std::atomic<bool>> speaking_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<uint64_t>> turn_ = std::make_shared<std::atomic<uint64_t>>(0);
};

}  // namespace assistant
