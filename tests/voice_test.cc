// Turns a recording into text the way the Speak button does, without the
// microphone:   voice_test MODEL_DIR SPEECH.wav "words expected"
// The WAV must be 16 kHz mono 16-bit. Also checks that silence and a too-short
// sound are reported, not turned into made-up words, and records the way the
// Speak button does, from a socket like the desktop's (OpenInput): the WAV in
// stereo, sent in odd-sized pieces; it stops by itself after the speech, and
// says so when the socket is closed early (the headset went).
#include "../src/voice.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/capsicum.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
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
#include <thread>
#include <vector>

using assistant::Voice;

// What std::thread starts one with: refused while `no_threads`, as the system does with its
// memory short.
// (Not under AddressSanitizer: it has a pthread_create of its own, and the two don't link.)
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define FBX_ASAN 1
#endif
#endif
#ifndef FBX_ASAN
static std::atomic<bool> no_threads{false};
extern "C" int pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*run)(void*), void* arg) {
    static const auto real = reinterpret_cast<decltype(&pthread_create)>(::dlsym(RTLD_NEXT, "pthread_create"));
    return no_threads ? EAGAIN : real(t, a, run, arg);
}
#endif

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

// Records from a socket fed `samples` (16-bit, `channels` interleaved), then holds
// it open (or closes it, if `close_after`) until recording has stopped by itself.
static Result record(Voice& v, std::vector<int16_t> samples, int channels, bool close_after, bool& by_itself) {
    int sv[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return {{}, "socketpair"};
    std::mutex m;
    std::condition_variable cv;
    bool stopped = false;
    std::thread feeder([&, fd = sv[1]] {
        const auto* p = reinterpret_cast<const uint8_t*>(samples.data());
        const size_t total = samples.size() * sizeof(int16_t);
        for (size_t at = 0; at < total;) {   // 1001 bytes at a time: samples split across reads
            const ssize_t n = ::send(fd, p + at, std::min<size_t>(1001, total - at), MSG_NOSIGNAL);
            if (n <= 0) break;
            at += static_cast<size_t>(n);
        }
        if (close_after) { ::close(fd); return; }
        std::unique_lock l(m);
        cv.wait_for(l, std::chrono::seconds(40), [&] { return stopped; });
        ::close(fd);
    });
    by_itself = false;
    const bool started = v.start(sv[0], 16000, channels, [&] {
        std::lock_guard l(m);
        by_itself = stopped = true;
        cv.notify_all();
    });
    if (!started) { feeder.join(); return {{}, "didn't start"}; }
    {
        std::unique_lock l(m);
        cv.wait_for(l, std::chrono::seconds(40), [&] { return stopped; });
    }
    Result r;
    bool done = false;
    v.stopAndTranscribe([&](std::string text, std::string error) {
        std::lock_guard l(m);
        r = {std::move(text), std::move(error)};
        done = true;
        cv.notify_all();
    });
    {
        std::unique_lock l(m);
        stopped = true;
        cv.notify_all();
        cv.wait(l, [&] { return done; });
    }
    feeder.join();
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

    // Through a socket, as from the desktop: the speech in stereo, then quiet.
    std::vector<int16_t> stereo;
    for (float f : pcm) { const auto x = static_cast<int16_t>(f * 32767.0f); stereo.push_back(x); stereo.push_back(x); }
    stereo.resize(stereo.size() + 16000 * 2 * 3, 0);
    bool by_itself = false;
    Result socket = record(v, stereo, 2, false, by_itself);
    std::printf("from a socket: \"%s\"%s%s\n", socket.text.c_str(), socket.error.empty() ? "" : " error: ", socket.error.c_str());
    if (!by_itself) { std::fprintf(stderr, "FAIL: it didn't stop by itself after the speech\n"); ++failed; }
    if (lower(socket.text).find(lower(argv[3])) == std::string::npos) { std::fprintf(stderr, "FAIL: from a socket, the words are missing\n"); ++failed; }

    // The desktop closes it early (the headset went): it stops, and says so.
    Result cut = record(v, std::vector<int16_t>(1600, 100), 1, true, by_itself);
    if (!by_itself || cut.error.find("microphone stopped") == std::string::npos) {
        std::fprintf(stderr, "FAIL: closed early gave \"%s\" / \"%s\"\n", cut.text.c_str(), cut.error.c_str());
        ++failed;
    }
    // What it can't record from is refused, and closed.
    int sv[2];
    (void)::socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    if (v.start(sv[0], 16000, 3, nullptr) || ::fcntl(sv[0], F_GETFD) != -1) { std::fprintf(stderr, "FAIL: 3 channels taken, or left open\n"); ++failed; }
    ::close(sv[1]);

#ifndef FBX_ASAN
    // No thread to be had (memory short): it says it couldn't start, and the microphone is
    // closed; and it records again once there is one.
    (void)::socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    no_threads = true;
    const bool started = v.start(sv[0], 16000, 1, nullptr);
    no_threads = false;
    if (started || v.recording() || ::fcntl(sv[0], F_GETFD) != -1) { std::fprintf(stderr, "FAIL: without a thread: started, or the microphone left open\n"); ++failed; }
    ::close(sv[1]);
    if (Result again = record(v, stereo, 2, false, by_itself); lower(again.text).find(lower(argv[3])) == std::string::npos) {
        std::fprintf(stderr, "FAIL: after that, it heard \"%s\" / \"%s\"\n", again.text.c_str(), again.error.c_str());
        ++failed;
    }
#endif

    std::printf(failed ? "voice: %d failed\n" : "voice: all passed\n", failed);
    return failed ? 1 : 0;
}
