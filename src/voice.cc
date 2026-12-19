#include "voice.h"
#include "endpoint.h"

#include <whisper.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/capsicum.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>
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
    int  mic = -1;            // /dev/dsp, read-only
    int  model_dir = -1;
    int  rate = Voice::kSampleRate;   // what the device actually gave us
    int  threads = 4;
    std::string model_file;

    std::atomic<bool> recording{false};
    std::atomic<bool> stop{false};
    std::atomic<bool> nobody_spoke{false};   // it stopped by itself, hearing no one
    std::thread recorder;
    std::vector<int16_t> heard;   // at `rate`, guarded by m

    whisper_context* ctx = nullptr;   // loaded before the sandbox (preload), then kept
    std::string language = "auto";    // guarded by m
    std::mutex whisper_m;             // one transcription at a time
};

State& state() {
    static State s;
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
    if (fd < 0) { error = "couldn't open the speech model"; return nullptr; }
    std::vector<uint8_t> bytes;
    const bool ok = readAll(fd, bytes);
    ::close(fd);
    if (!ok) { error = "couldn't read the speech model"; return nullptr; }
    whisper_context_params cp = whisper_context_default_params();
    cp.use_gpu = gpu;
    s.ctx = whisper_init_from_buffer_with_params(bytes.data(), bytes.size(), cp);
    if (!s.ctx) error = "the speech model couldn't be loaded";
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
    int16_t buf[2048];
    bool by_itself = false;
    Endpoint endpoint(s.rate);
    while (!s.stop.load()) {
        pollfd p{s.mic, POLLIN, 0};
        const int rc = ::poll(&p, 1, 100);
        if (rc < 0 && errno != EINTR) break;
        if (rc <= 0) continue;
        const ssize_t n = ::read(s.mic, buf, sizeof(buf));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) break;
        const size_t got = static_cast<size_t>(n) / sizeof(int16_t);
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
    (void)::ioctl(s.mic, SNDCTL_DSP_HALT_INPUT, nullptr);   // the device stops capturing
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

    // Opening the device doesn't start capturing: that begins with the first read.
    s.mic = ::open("/dev/dsp", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (s.mic < 0) {
        reason_ = std::string("The microphone couldn't be opened: ") + std::strerror(errno);
        return;
    }
    int fmt = AFMT_S16_LE, channels = 1, rate = kSampleRate;
    if (::ioctl(s.mic, SNDCTL_DSP_SETFMT, &fmt) != 0 || fmt != AFMT_S16_LE ||
        ::ioctl(s.mic, SNDCTL_DSP_CHANNELS, &channels) != 0 || channels != 1 ||
        ::ioctl(s.mic, SNDCTL_DSP_SPEED, &rate) != 0 || rate < 8000) {
        reason_ = "The microphone doesn't record in a format voice input can use.";
        ::close(s.mic);
        s.mic = -1;
        return;
    }
    s.rate = rate;
    cap_rights_t rights;
    cap_rights_init(&rights, CAP_READ, CAP_IOCTL, CAP_EVENT, CAP_FCNTL, CAP_FSTAT);
    (void)cap_rights_limit(s.mic, &rights);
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
        std::cerr << "[Assistant] voice: " << error << "\n";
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

bool Voice::start(std::function<void()> stopped) {
    State& s = state();
    if (!available_ || s.recording.load()) return false;
    joinRecorder();   // a finished one
    {
        std::lock_guard l(s.m);
        s.heard.clear();
    }
    s.stop = false;
    s.nobody_spoke = false;
    s.recording = true;
    s.recorder = std::thread(recordLoop, std::move(stopped));
    return true;
}

void Voice::cancel() {
    joinRecorder();
    std::lock_guard l(state().m);
    state().heard.clear();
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
    if (s.nobody_spoke.exchange(false)) { done({}, "Didn't hear anyone speak: is the microphone on?"); return; }
    transcribe(toWhisper(heard, s.rate), std::move(done));
}

void Voice::transcribe(std::vector<float> pcm, std::function<void(std::string, std::string)> done) {
    if (state().model_file.empty()) { done({}, reason_); return; }
    std::string language;
    {
        std::lock_guard l(state().m);
        language = state().language;
    }
    std::thread([pcm = std::move(pcm), done = std::move(done), language = std::move(language)] {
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
        if (!ctx) { done({}, "Voice: " + error + "."); return; }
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
    }).detach();
}

}  // namespace assistant
