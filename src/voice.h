#pragma once
// Voice input: record from the microphone, then turn speech into text on this
// computer with whisper.cpp. Nothing leaves the machine until the text is sent.
//
// The microphone comes from the desktop (com.freebsdx.Audio OpenInput): a socket
// of 16-bit samples from the input in use, the built-in one or a headset's, which
// start() is handed for each time it listens. The app is sandboxed, so the speech
// model is loaded in prepare(), before the sandbox starts, on the graphics chip
// when there is one: the sandbox can't open it later, and on the processor a
// sentence takes ten times as long.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace assistant {

class Voice {
public:
    // Before the sandbox. `model_dir` is an open directory descriptor holding a
    // ggml-*.bin whisper model (see modelNames()). Safe to call once.
    void prepare(int model_dir);
    // Before the sandbox: loads the model now, on the GPU if there is one (prepare
    // does). True if it's loaded.
    bool preload();
    // The language spoken, as a two-letter code ("ko", "en"): the desktop's.
    // Unknown to whisper or empty: it works it out from the speech (slower).
    void setLanguage(const std::string& code);

    // Ready to record? If not, why not (for the person to read).
    [[nodiscard]] bool available() const { return available_; }
    [[nodiscard]] const std::string& unavailableReason() const { return reason_; }
    [[nodiscard]] const std::string& modelName() const { return model_name_; }

    [[nodiscard]] bool recording() const;

    // Starts recording from `mic` (16-bit little-endian samples, `channels`
    // interleaved, at `rate`; it's closed when recording ends) on a worker thread.
    // False if it couldn't start (then `mic` is closed too). It stops by itself
    // once the speaker has gone quiet after speaking, when nobody speaks at all
    // (see Endpoint), at kMaxSeconds, or when the desktop closes `mic` (the
    // headset went, or the microphone was blocked), and then calls `stopped` (on
    // that thread). `wait_for_speech`: seconds to wait for someone to start
    // speaking (0: Endpoint's usual).
    bool start(int mic, int rate, int channels, std::function<void()> stopped, double wait_for_speech = 0);
    // Stops recording and turns what was heard into text on a worker thread;
    // `done(text, error)` runs on that thread: post it to the UI yourself.
    void stopAndTranscribe(std::function<void(std::string text, std::string error)> done);
    // Turns 16 kHz mono samples (-1..1) into text, the same way, on a worker
    // thread. Needs only the model, not the microphone.
    void transcribe(std::vector<float> pcm, std::function<void(std::string text, std::string error)> done);
    // Stops recording and throws away what was heard.
    void cancel();
    // As the program ends: cancel(), and no transcription starts any more. False if one is at
    // work: then end with _exit. Its threads are OpenMP's, which is taken down when main
    // returns, and one still at work crashes on that. (Whisper can't be stopped at once.)
    [[nodiscard]] bool end();

    static constexpr int kMaxSeconds = 30;
    static constexpr int kSampleRate = 16000;   // what whisper expects

private:
    bool        available_ = false;
    std::string reason_ = "Voice isn't set up.";
    std::string model_name_;
};

// stopAndTranscribe's error when nobody spoke at all.
inline constexpr const char* kHeardNobody = "Didn't hear anyone speak: is the microphone on?";

// The model files looked for, best first.
const char* const* modelNames();

}  // namespace assistant
