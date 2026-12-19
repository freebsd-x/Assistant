// Turns a recording into text the way the Speak button does, without the
// microphone:   voice_test MODEL_DIR SPEECH.wav "words expected"
// The WAV must be 16 kHz mono 16-bit. Also checks that silence and a too-short
// sound are reported, not turned into made-up words.
#include "../src/voice.h"

#include <fcntl.h>
#include <sys/capsicum.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

using assistant::Voice;

struct Result { std::string text, error; };

static Result run(Voice& v, std::vector<float> pcm) {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    Result r;
    v.transcribe(std::move(pcm), [&](std::string text, std::string error) {
        std::lock_guard l(m);
        r = {std::move(text), std::move(error)};
        done = true;
        cv.notify_all();
    });
    std::unique_lock l(m);
    cv.wait(l, [&] { return done; });
    return r;
}

static std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

int main(int argc, char** argv) {
    if (argc != 4) { std::fprintf(stderr, "usage: voice_test MODEL_DIR SPEECH.wav \"expected words\"\n"); return 2; }
    const int dir = ::open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    Voice v;
    v.prepare(dir);
    if (v.modelName().empty()) { std::fprintf(stderr, "FAIL: no model in %s\n", argv[1]); return 1; }
    std::printf("model: %s; microphone: %s\n", v.modelName().c_str(),
                v.available() ? "ready" : v.unavailableReason().c_str());

    std::ifstream f(argv[2], std::ios::binary);
    std::string wav((std::istreambuf_iterator<char>(f)), {});
    // As in the app: the model loaded (on the GPU if there is one), then the sandbox.
    if (!v.preload()) { std::fprintf(stderr, "FAIL: the model couldn't be loaded\n"); return 1; }
    if (const char* lang = std::getenv("VOICE_LANGUAGE")) v.setLanguage(lang);
    if (cap_enter() != 0 && errno != ENOSYS) { std::fprintf(stderr, "FAIL: cap_enter\n"); return 1; }
    const size_t data = wav.find("data");
    if (wav.size() < 44 || data == std::string::npos) { std::fprintf(stderr, "FAIL: not a WAV\n"); return 1; }
    std::vector<float> pcm;
    for (size_t i = data + 8; i + 1 < wav.size(); i += 2) {
        int16_t s;
        std::memcpy(&s, wav.data() + i, 2);
        pcm.push_back(static_cast<float>(s) / 32768.0f);
    }

    int failed = 0;
    const auto t0 = std::chrono::steady_clock::now();
    Result speech = run(v, pcm);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("heard (%.1f s of audio in %.1f s): \"%s\"%s%s\n", static_cast<double>(pcm.size()) / 16000.0, secs,
                speech.text.c_str(), speech.error.empty() ? "" : " error: ", speech.error.c_str());
    if (lower(speech.text).find(lower(argv[3])) == std::string::npos) { std::fprintf(stderr, "FAIL: expected words missing\n"); ++failed; }

    Result silence = run(v, std::vector<float>(16000 * 3, 0.0f));
    if (!silence.text.empty() || silence.error.empty()) { std::fprintf(stderr, "FAIL: silence gave \"%s\"\n", silence.text.c_str()); ++failed; }
    Result blip = run(v, std::vector<float>(16000 / 4, 0.2f));
    if (!blip.text.empty() || blip.error.empty()) { std::fprintf(stderr, "FAIL: a blip gave \"%s\"\n", blip.text.c_str()); ++failed; }

    std::printf(failed ? "voice: %d failed\n" : "voice: all passed\n", failed);
    return failed ? 1 : 0;
}
