#include "voice.h"
#include "endpoint.h"
#include "shared/aside.h"

#include <whisper.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <iostream>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace assistant {

namespace {

// Multilingual first (Korean and English both work), bigger is better.
constexpr const char* kModelNames[] = {
    "ggml-small.bin", "ggml-base.bin", "ggml-tiny.bin",
    "ggml-small.en.bin", "ggml-base.en.bin", "ggml-tiny.en.bin", nullptr,
};

struct State {
    std::mutex m;
    int  mic = -1;            // from the desktop, while recording (the recorder closes it)
    int  model_dir = -1;
    int  rate = Voice::kSampleRate;   // what the desktop gives
    int  channels = 1;
    double wait_for_speech = Endpoint::kWaitForSpeech;
    int  threads = 4;
    std::string model_file;

    std::atomic<bool> recording{false};
    std::atomic<bool> stop{false};
    std::atomic<bool> nobody_spoke{false};   // it stopped by itself, hearing no one
    std::atomic<bool> cut_off{false};        // the desktop closed the microphone
    std::thread recorder;
    std::vector<int16_t> heard;   // at `rate`, guarded by m

    whisper_context* ctx = nullptr;   // loaded before the sandbox (preload), then kept
    std::string language = "auto";    // guarded by m
    std::mutex whisper_m;             // one transcription at a time
};

// Never destroyed: as the program ends, a transcription may still be using it (its thread is
// detached), and destroying `recorder` while it runs ends the program with an abort.
State& state() {
    static State& s = *new State;
    return s;
}

void quietWhisper() {
    whisper_log_set([](enum ggml_log_level level, const char* text, void*) {
        if (level >= GGML_LOG_LEVEL_ERROR) std::cerr << "[Assistant] whisper: " << text;
    }, nullptr);
}

bool readAll(int fd, std::vector<uint8_t>& out) {
    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_size <= 0) return false;
    out.resize(static_cast<size_t>(st.st_size));
    size_t done = 0;
    while (done < out.size()) {
        const ssize_t n = ::read(fd, out.data() + done, out.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

// `gpu`: only before the sandbox (the GPU's device can't be opened in it).
whisper_context* loadModel(std::string& error, bool gpu) {
    State& s = state();
    if (s.ctx) return s.ctx;
    const int fd = ::openat(s.model_dir, s.model_file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { error = "Voice: couldn't open the speech model."; return nullptr; }
    std::vector<uint8_t> bytes;
    const bool ok = readAll(fd, bytes);
    ::close(fd);
    if (!ok) { error = "Voice: couldn't read the speech model."; return nullptr; }
    whisper_context_params cp = whisper_context_default_params();
    cp.use_gpu = gpu;
    s.ctx = whisper_init_from_buffer_with_params(bytes.data(), bytes.size(), cp);
    if (!s.ctx) error = "Voice: the speech model couldn't be loaded.";
    return s.ctx;
}

// 16-bit samples at `rate` → floats at 16 kHz.
std::vector<float> toWhisper(const std::vector<int16_t>& in, int rate) {
    std::vector<float> out;
    if (in.empty()) return out;
    if (rate == Voice::kSampleRate) {
        out.reserve(in.size());
        for (int16_t v : in) out.push_back(static_cast<float>(v) / 32768.0f);
        return out;
    }
    const double step = static_cast<double>(rate) / Voice::kSampleRate;
    const size_t n = static_cast<size_t>(static_cast<double>(in.size()) / step);
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const double pos = static_cast<double>(i) * step;
        const size_t a = static_cast<size_t>(pos);
        const size_t b = std::min(a + 1, in.size() - 1);
        const double f = pos - static_cast<double>(a);
        out.push_back(static_cast<float>((in[a] * (1.0 - f) + in[b] * f) / 32768.0));
    }
    return out;
}

void recordLoop(std::function<void()> stopped) {
    State& s = state();
    const size_t max_samples = static_cast<size_t>(s.rate) * Voice::kMaxSeconds;
    const size_t frame = static_cast<size_t>(s.channels) * sizeof(int16_t);
    uint8_t raw[4096];
    size_t have = 0;      // bytes in raw (a socket can split a sample)
    int16_t buf[2048];
    bool by_itself = false;
    Endpoint endpoint(s.rate, s.wait_for_speech);
    while (!s.stop.load()) {
        pollfd p{s.mic, POLLIN, 0};
        const int rc = ::poll(&p, 1, 100);
        if (rc < 0 && errno != EINTR) break;
        if (rc <= 0) continue;
        const ssize_t n = ::read(s.mic, raw + have, sizeof(raw) - have);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) {   // the desktop closed it: the headset went, or the microphone was blocked
            s.cut_off = true;
            by_itself = true;
            break;
        }
        have += static_cast<size_t>(n);
        const size_t got = have / frame;
        for (size_t i = 0; i < got; ++i) {   // (both channels, when it's stereo)
            int sum = 0;
            for (int c = 0; c < s.channels; ++c) {
                int16_t v;
                std::memcpy(&v, raw + i * frame + static_cast<size_t>(c) * sizeof(int16_t), sizeof(v));
                sum += v;
            }
            buf[i] = static_cast<int16_t>(sum / s.channels);
        }
        have -= got * frame;
        std::memmove(raw, raw + got * frame, have);
        std::lock_guard l(s.m);
        s.heard.insert(s.heard.end(), buf, buf + got);
        if (s.heard.size() >= max_samples) { by_itself = true; break; }   // long enough: stop listening
        // They've finished speaking (or never started): stop listening.
        const Endpoint::Heard heard = endpoint.feed(buf, got);
        if (heard != Endpoint::Heard::Listening) {
            s.nobody_spoke = heard == Endpoint::Heard::Nothing;
            by_itself = true;
            break;
        }
    }
    ::close(s.mic);   // the desktop stops recording
    s.mic = -1;
    s.recording = false;
    if (by_itself && stopped) stopped();
}

void joinRecorder() {
    State& s = state();
    s.stop = true;
    if (s.recorder.joinable()) s.recorder.join();
}

}  // namespace

const char* const* modelNames() { return kModelNames; }

void Voice::prepare(int model_dir) {
    State& s = state();
    quietWhisper();
    const long cpus = ::sysconf(_SC_NPROCESSORS_ONLN);
    s.threads = static_cast<int>(std::clamp(cpus, 1L, 8L));

    s.model_dir = model_dir;
    if (model_dir < 0) { reason_ = "Voice needs the Assistant's folder, which couldn't be opened."; return; }
    for (const char* const* name = kModelNames; *name; ++name) {
        struct stat st{};
        if (::fstatat(model_dir, *name, &st, 0) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            s.model_file = *name;
            break;
        }
    }
    if (s.model_file.empty()) {
        reason_ = "Voice needs a speech model: see the Assistant's README.";
        return;
    }
    model_name_ = s.model_file;
    available_ = true;
    reason_.clear();
    (void)preload();
}

bool Voice::preload() {
    State& s = state();
    if (s.model_file.empty()) return false;
    std::lock_guard l(s.whisper_m);
    if (s.ctx) return true;
    std::string error;
    const auto t0 = std::chrono::steady_clock::now();
    if (!loadModel(error, /*gpu=*/true)) {
        std::cerr << "[Assistant] " << error << "\n";
        return false;
    }
    std::cerr << "[Assistant] voice: " << s.model_file << " loaded in "
              << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()
              << " ms\n";
    return true;
}

void Voice::setLanguage(const std::string& code) {
    State& s = state();
    std::lock_guard l(s.m);
    s.language = !code.empty() && whisper_lang_id(code.c_str()) >= 0 ? code : "auto";
}

bool Voice::recording() const { return state().recording.load(); }

bool Voice::start(int mic, int rate, int channels, std::function<void()> stopped, double wait_for_speech) {
    State& s = state();
    if (!available_ || s.recording.load() || mic < 0 || rate < 8000 || rate > 48000 ||
        channels < 1 || channels > 2) {
        if (mic >= 0) ::close(mic);
        return false;
    }
    joinRecorder();   // a finished one
    s.mic = mic;
    s.rate = rate;
    s.channels = channels;
    s.wait_for_speech = wait_for_speech > 0 ? wait_for_speech : Endpoint::kWaitForSpeech;
    {
        std::lock_guard l(s.m);
        s.heard.clear();
    }
    s.stop = false;
    s.nobody_spoke = false;
    s.cut_off = false;
    s.recording = true;
    try {
        s.recorder = std::thread(recordLoop, std::move(stopped));
    } catch (const std::system_error& e) {   // (memory short: no thread to be had. Later would miss what's said)
        std::cerr << "[Assistant] voice: couldn't start recording: " << e.what() << "\n";
        s.recording = false;
        s.mic = -1;
        ::close(mic);
        return false;
    }
    return true;
}

void Voice::cancel() {
    joinRecorder();
    std::lock_guard l(state().m);
    state().heard.clear();
}

bool Voice::end() {
    cancel();
    return state().whisper_m.try_lock();   // (kept for good: none starts any more)
}

void Voice::stopAndTranscribe(std::function<void(std::string, std::string)> done) {
    joinRecorder();
    State& s = state();
    std::vector<int16_t> heard;
    {
        std::lock_guard l(s.m);
        heard.swap(s.heard);
    }
    // (In a noisy room the recording isn't silent, and whisper would make up words.)
    if (s.nobody_spoke.exchange(false)) { done({}, kHeardNobody); return; }
    // Cut off before anything much was said: say why, not "too short".
    if (s.cut_off.exchange(false) && heard.size() < static_cast<size_t>(s.rate) / 2) {
        done({}, "The microphone stopped: the headset may have disconnected, or it was blocked (Privacy).");
        return;
    }
    transcribe(toWhisper(heard, s.rate), std::move(done));
}

void Voice::transcribe(std::vector<float> pcm, std::function<void(std::string, std::string)> done) {
    if (state().model_file.empty()) { done({}, reason_); return; }
    std::string language;
    {
        std::lock_guard l(state().m);
        language = state().language;
    }
    fbx::aside([pcm = std::move(pcm), done = std::move(done), language = std::move(language)] {
        if (pcm.size() < Voice::kSampleRate / 2) { done({}, "That was too short to hear."); return; }
        double sum = 0;
        for (float v : pcm) sum += static_cast<double>(v) * v;
        if (std::sqrt(sum / static_cast<double>(pcm.size())) < 0.003) {
            // Whisper "hears" words in silence; better to say nothing came through.
            done({}, "Didn't hear anything: is the microphone on?");
            return;
        }

        State& st = state();
        std::lock_guard l(st.whisper_m);
        std::string error;
        whisper_context* ctx = loadModel(error, /*gpu=*/false);   // (if preload couldn't)
        if (!ctx) { done({}, error); return; }
        whisper_full_params p = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        p.n_threads = st.threads;
        p.language = language.c_str();
        p.translate = false;
        p.no_timestamps = true;
        p.print_progress = false;
        p.print_realtime = false;
        p.print_special = false;
        p.print_timestamps = false;
        if (whisper_full(ctx, p, pcm.data(), static_cast<int>(pcm.size())) != 0) {
            done({}, "Voice: the speech couldn't be turned into text.");
            return;
        }
        std::string text;
        const int n = whisper_full_n_segments(ctx);
        for (int i = 0; i < n; ++i) text += whisper_full_get_segment_text(ctx, i);
        const auto first = text.find_first_not_of(" \t\n");
        text = first == std::string::npos ? std::string() : text.substr(first);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\n')) text.pop_back();
        if (text.empty()) { done({}, "Didn't catch that; try again."); return; }
        done(std::move(text), {});
    });
}

}  // namespace assistant
