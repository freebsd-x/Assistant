#pragma once
// When to stop listening: after someone has spoken and then gone quiet for a
// moment, or when nobody has said anything for a while. It goes by loudness,
// measured against the room's own background noise (learned from the first
// moments, and kept up to date while nobody is speaking), so a fan or a hum
// isn't taken for speech. Needs no model and no microphone: feed it samples.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace assistant {

class Endpoint {
public:
    enum class Heard { Listening, Finished, Nothing };

    static constexpr double kFrameSeconds   = 0.03;  // judged 30 ms at a time
    static constexpr double kQuietToStop    = 1.2;   // this long quiet after speech: done
    static constexpr double kSpeechAtLeast  = 0.3;   // less than this isn't speech (a click, a cough)
    static constexpr double kWaitForSpeech  = 8.0;   // nobody spoke this long: give up
    static constexpr double kLouderThanRoom = 3.0;   // speech is this many times the background
    static constexpr double kQuietestSpeech = 0.004; // and at least this loud (of full scale; a quiet mic)

    // `wait_for_speech`: how long to wait for someone to start (a follow-up waits less).
    explicit Endpoint(int rate, double wait_for_speech = kWaitForSpeech)
        : frame_(std::max<size_t>(1, static_cast<size_t>(rate * kFrameSeconds))), wait_(wait_for_speech) {}

    // Feeds 16-bit samples; says whether to keep listening.
    Heard feed(const int16_t* samples, size_t n) {
        for (size_t i = 0; i < n && result_ == Heard::Listening; ++i) {
            const double v = samples[i] / 32768.0;
            sum_ += v * v;
            if (++in_frame_ == frame_) judge(std::sqrt(sum_ / static_cast<double>(frame_)));
        }
        return result_;
    }

    [[nodiscard]] Heard result() const { return result_; }

private:
    static size_t frames(double seconds) { return static_cast<size_t>(seconds / kFrameSeconds + 0.5); }

    void judge(double level) {
        sum_ = 0;
        in_frame_ = 0;
        ++seen_;
        // The first frames teach it the room (people rarely speak in the first 0.15 s).
        if (seen_ <= 5) {
            room_ = seen_ == 1 ? level : std::min(room_, level);
            return;
        }
        const bool speech = level > std::max(room_ * kLouderThanRoom, kQuietestSpeech);
        if (speech) {
            ++spoken_;
            quiet_ = 0;
        } else {
            room_ = room_ * 0.95 + level * 0.05;   // the background drifts; follow it
            ++quiet_;
        }
        if (spoken_ >= frames(kSpeechAtLeast)) {
            if (quiet_ >= frames(kQuietToStop)) result_ = Heard::Finished;
        } else if (seen_ >= frames(wait_)) {
            result_ = Heard::Nothing;
        }
    }

    size_t frame_;
    double wait_;           // seconds to wait for speech to start
    size_t in_frame_ = 0;
    double sum_ = 0;
    size_t seen_ = 0, spoken_ = 0, quiet_ = 0;
    double room_ = 0;
    Heard result_ = Heard::Listening;
};

}  // namespace assistant
