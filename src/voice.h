#pragma once
// Voice input: record from the microphone, then turn speech into text on this
// computer with whisper.cpp. Nothing leaves the machine until the text is sent.
//
// The app is sandboxed, so everything that touches the filesystem or a device
// happens in prepare(), before the sandbox starts: the microphone is opened
// (and limited to reading), and the speech model is loaded, on the graphics
// chip when there is one: the sandbox can't open it later, and on the processor
// a sentence takes ten times as long.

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
    // does, once the microphone is ready). True if it's loaded.
    bool preload();
    // The language spoken, as a two-letter code ("ko", "en"): the desktop's.
    // Unknown to whisper or empty: it works it out from the speech (slower).
    void setLanguage(const std::string& code);

    // Ready to record? If not, why not (for the person to read).
    [[nodiscard]] bool available() const { return available_; }
    [[nodiscard]] const std::string& unavailableReason() const { return reason_; }
    [[nodiscard]] const std::string& modelName() const { return model_name_; }

    [[nodiscard]] bool recording() const;

    // Starts recording on a worker thread. False if it couldn't start. It stops
    // by itself once the speaker has gone quiet after speaking, when nobody
    // speaks at all (see Endpoint), or at kMaxSeconds, and then calls `stopped`
    // (on that thread).
    bool start(std::function<void()> stopped);
    // Stops recording and turns what was heard into text on a worker thread;
    // `done(text, error)` runs on that thread: post it to the UI yourself.
    void stopAndTranscribe(std::function<void(std::string text, std::string error)> done);
    // Turns 16 kHz mono samples (-1..1) into text, the same way, on a worker
    // thread. Needs only the model, not the microphone.
    void transcribe(std::vector<float> pcm, std::function<void(std::string text, std::string error)> done);
    // Stops recording and throws away what was heard.
    void cancel();

    static constexpr int kMaxSeconds = 30;
    static constexpr int kSampleRate = 16000;   // what whisper expects

private:
    bool        available_ = false;
    std::string reason_ = "Voice isn't set up.";
    std::string model_name_;
};

// The model files looked for, best first.
const char* const* modelNames();

}  // namespace assistant
