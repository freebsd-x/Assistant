// When listening stops by itself (src/endpoint.h), on made-up sound: a room's
// hum, speech as a louder tone with short gaps between words, and pauses.
#include "../src/endpoint.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using assistant::Endpoint;

namespace {

constexpr int kRate = 16000;
int failed = 0;

void check(bool ok, const std::string& what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what.c_str()); ++failed; }
}

struct Sound {
    std::vector<int16_t> s;
    std::mt19937 rng{7};
    double hum;   // the room's background, of full scale
    explicit Sound(double room) : hum(room) {}

    Sound& quiet(double secs) { return add(secs, 0.0); }
    Sound& speak(double secs, double loud = 0.15) { return add(secs, loud); }
    // Words with short gaps (shorter than a pause), as people talk.
    Sound& words(int n) {
        for (int i = 0; i < n; ++i) speak(0.35).quiet(0.15);
        return *this;
    }
    Sound& add(double secs, double loud) {
        std::normal_distribution<double> noise(0.0, hum);
        const size_t n = static_cast<size_t>(secs * kRate);
        for (size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(s.size()) / kRate;
            const double v = noise(rng) + loud * std::sin(2 * M_PI * 220 * t);
            s.push_back(static_cast<int16_t>(std::clamp(v, -1.0, 1.0) * 32767));
        }
        return *this;
    }
};

// Fed as the microphone gives it (2048 bytes at a time): when it stopped, in seconds.
struct Outcome { Endpoint::Heard heard; double at; };
Outcome listen(const Sound& in, int rate = kRate, double wait = Endpoint::kWaitForSpeech) {
    Endpoint e(rate, wait);
    for (size_t i = 0; i < in.s.size(); i += 1024) {
        const size_t n = std::min<size_t>(1024, in.s.size() - i);
        if (e.feed(in.s.data() + i, n) != Endpoint::Heard::Listening)
            return {e.result(), static_cast<double>(i + n) / rate};
    }
    return {e.result(), static_cast<double>(in.s.size()) / rate};
}

const char* name(Endpoint::Heard h) {
    return h == Endpoint::Heard::Finished ? "finished" : h == Endpoint::Heard::Nothing ? "nothing" : "listening";
}

void expect(const char* what, const Outcome& o, Endpoint::Heard heard, double from, double to) {
    std::printf("%-44s %-9s at %.2f s\n", what, name(o.heard), o.at);
    check(o.heard == heard, std::string(what) + ": " + name(o.heard) + ", not " + name(heard));
    check(o.at >= from && o.at <= to, std::string(what) + ": stopped at " + std::to_string(o.at) + " s");
}

}  // namespace

int main() {
    // Speaks for 2.5 s after half a second, then stops talking: done about 1.2 s later.
    expect("speech, then quiet (silent room)", listen(Sound(0.0005).quiet(0.5).words(5).quiet(5)),
           Endpoint::Heard::Finished, 3.0 + 1.0, 3.0 + 1.5);
    // The gaps between words don't stop it.
    expect("same in a noisy room (fan)", listen(Sound(0.02).quiet(0.5).words(5).quiet(5)),
           Endpoint::Heard::Finished, 3.0 + 1.0, 3.0 + 1.5);
    // A pause to think (under 1.2 s) doesn't end it either.
    expect("a 0.8 s pause in the middle", listen(Sound(0.002).quiet(0.5).words(3).quiet(0.8).words(3).quiet(5)),
           Endpoint::Heard::Finished, 4.3 + 1.0, 4.3 + 1.5);
    // Nobody speaks: gives up after 8 s.
    expect("nobody speaks", listen(Sound(0.002).quiet(12)), Endpoint::Heard::Nothing, 7.8, 8.3);
    expect("nobody speaks, noisy room", listen(Sound(0.03).quiet(12)), Endpoint::Heard::Nothing, 7.8, 8.3);
    // Listening for more after an answer waits less (5 s), and still hears a reply.
    expect("a follow-up nobody answers", listen(Sound(0.002).quiet(12), kRate, 5.0), Endpoint::Heard::Nothing, 4.8, 5.3);
    expect("a follow-up answered after 2 s", listen(Sound(0.002).quiet(2).words(3).quiet(5), kRate, 5.0),
           Endpoint::Heard::Finished, 3.5 + 1.0, 3.5 + 1.5);
    // A click isn't speech: still waiting for some.
    expect("one click, then nothing", listen(Sound(0.002).quiet(1).speak(0.06, 0.5).quiet(11)),
           Endpoint::Heard::Nothing, 7.8, 8.3);
    // A quiet microphone (speech at about 1% of full scale) is still heard.
    expect("a quiet microphone", listen(Sound(0.0005).quiet(0.5).speak(2.0, 0.012).quiet(5)),
           Endpoint::Heard::Finished, 2.5 + 1.0, 2.5 + 1.5);
    // Starts talking late (after 6 s): still heard, then done.
    expect("starts speaking after 6 s", listen(Sound(0.002).quiet(6).words(4).quiet(5)),
           Endpoint::Heard::Finished, 8.0 + 1.0, 8.0 + 1.5);
    // Keeps talking: never stops by itself (the 30 s limit is the recorder's).
    expect("talks without pausing", listen(Sound(0.002).quiet(0.5).words(30)),
           Endpoint::Heard::Listening, 15.0, 15.6);
    // A device that gave 48 kHz instead: same timing.
    {
        Sound fast(0.002);
        fast.quiet(0.5 * 3).speak(2.0 * 3).quiet(5 * 3);   // 3× the samples at 16 kHz = the same seconds at 48 kHz
        expect("at 48 kHz", listen(fast, 48000), Endpoint::Heard::Finished, 2.5 + 1.0, 2.5 + 1.5);
    }

    std::printf(failed ? "endpoint: %d failed\n" : "endpoint: all passed\n", failed);
    return failed ? 1 : 0;
}
