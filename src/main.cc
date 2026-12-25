// Assistant.xapp — ask an AI in plain words, typed or spoken. It can check the
// time and the weather, and read and write your notes and calendar.
//
// The person chooses the AI server in Settings: Claude, an OpenAI-style service
// (ChatGPT, Gemini), or a model on this computer (Ollama, llama.cpp). The desktop
// asks them once before the app may connect to each server.

#include "chat.h"
#include "chats.h"
#include "http.h"
#include "memory.h"
#include "servers.h"
#include "speech.h"
#include "store.h"
#include "tools.h"
#ifdef ASSISTANT_VOICE
#include "quick.h"
#include "voice.h"
#endif

#include <xkit/application.h>
#include <xkit/audio_player.h>
#include <xkit/file_dialog.h>
#include <xkit/translator.h>
#include <xkit/widget.h>
#include <xkit/xbus_client.h>
#include <shared/protocol.h>

#include <algorithm>
#include <optional>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <ctime>
#include <functional>
#include <thread>
#include <memory>
#include <string>

using namespace fbx::xkit;
using namespace fbx::xrender;
using namespace fbx::shared;
using namespace assistant;

namespace {

XBusClient* g_xbus = nullptr;

// settings.json, or what earlier versions kept (api_key, model), or the environment.
Settings loadSettings() {
    std::string text;
    Json j;
    if (storeRead("settings.json", text) && Json::parse(text, j)) return Settings::fromJson(j);
    Settings s;
    std::string key, model;
    if (storeRead("api_key", key)) key = trim(key);
    if (key.empty())
        if (const char* env = std::getenv("ANTHROPIC_API_KEY")) key = trim(env);
    if (storeRead("model", model)) model = trim(model);
    s.of("anthropic") = {"", model, key};
    return s;
}

bool saveSettings(const Settings& s) {
    if (!storeWrite("settings.json", s.toJson().dump() + "\n")) return false;
    (void)storeRemove("api_key");   // now in settings.json
    (void)storeRemove("model");
    return true;
}

int64_t nowSeconds() { return static_cast<int64_t>(std::time(nullptr)); }

// "14:05" today, "Dec 17" this year, "Dec 17, 2025" before.
std::string whenText(int64_t t) {
    const std::time_t then_t = static_cast<std::time_t>(t), now_t = std::time(nullptr);
    std::tm then{}, now{};
    ::localtime_r(&then_t, &then);
    ::localtime_r(&now_t, &now);
    char buf[32];
    const std::string fmt = then.tm_year != now.tm_year ? tr("%b %e, %Y") : then.tm_yday == now.tm_yday ? std::string("%H:%M")
                                                                                              : tr("%b %e");
    std::strftime(buf, sizeof(buf), fmt.c_str(), &then);
    std::string out(buf);
    if (const auto two = out.find("  "); two != std::string::npos) out.erase(two, 1);   // (%e pads with a space)
    return out;
}

// A file's size as fileText gives it ("48 bytes", "2 KB", "the first 32 KB of 51 KB"),
// in the desktop's language.
std::string sizeShown(const std::string& size) {
    const auto one = [](const std::string& n) {
        if (n.ends_with(" bytes")) return trf("{0} bytes", {n.substr(0, n.size() - 6)});
        if (n.ends_with(" byte")) return trf("{0} byte", {n.substr(0, n.size() - 5)});
        return n;   // ("2 KB", "1.5 MB")
    };
    if (size.starts_with("the first ")) {
        const size_t of = size.find(" of ");
        if (of != std::string::npos)
            return trf("the first {0} of {1}", {one(size.substr(10, of - 10)), one(size.substr(of + 4))});
    }
    return one(size);
}

std::string shortModel(const ServerConfig& c) {
    for (const ClaudeModel& m : claudeModels())
        if (c.model == m.id) {
            std::string label = m.label;
            return label.substr(0, label.find(" —"));
        }
    return c.model;
}

}  // namespace

// Listening, as the Speak button does; while it listens, done talking. Set when
// the window is built; Super+H reaches it as "listen" (--open listen, or the
// desktop asking the open Assistant). `more`: listening for more after an answer
// (hands-free: it waits less, and "that's all" ends it).
static std::function<void(bool more)> g_listen;

// Hands-free follow-ups: a spoken question answered aloud is followed by listening
// for more, once the answer has been said (Settings: Follow-ups).
static bool g_follow_up = false;        // when what's being said ends, listen for more
static bool g_listening_more = false;   // this listen is one of those
static uint64_t g_follow_turn = 0;      // a follow-up on its way is for this turn only
// A file dropped on the window, from Files (set once the window is built).
static std::function<void(const std::string& path)> g_dropped;
static std::function<void()> g_listen_more;   // the cue, then listening (set with g_listen)
constexpr double kFollowUpWait = 5.0;   // seconds for them to start
constexpr int kFollowUpPause = 700;     // ms after the answer before listening (the cue is in it)
static void cancelFollowUp() {
    g_follow_up = false;
    ++g_follow_turn;
}

// The header's title: the name the person gave it, else "Assistant" (and the window's).
static std::shared_ptr<TextWidget> g_title;
static void showName(const std::string& chosen) {
    const std::string name = chosen.empty() ? tr("Assistant") : chosen;
    if (g_title) g_title->setText(name);
    XApplication::setTitle(name);
}

// Answers read aloud (Settings: Read aloud), through the desktop's sound service.
static Speaker g_speaker;
static std::unique_ptr<AudioPlayer> g_player;
static bool g_by_voice = false;   // the question being sent was spoken
// `speak` is the setting: "off", "voice" or "always".
static bool wantsSpoken(const std::string& speak, bool by_voice) {
    return speak == "always" || (speak == "voice" && by_voice);
}

// A change the AI wants to make, waiting for Allow or Don't Allow (tools.h's setAsk).
// Stop and Esc are a no.
struct Asking {
    std::mutex m;
    std::condition_variable cv;
    bool waiting = false;
    std::optional<bool> answer;
};
static Asking g_asking;
static void answerAsk(bool yes) {
    std::lock_guard l(g_asking.m);
    if (!g_asking.waiting || g_asking.answer) return;
    g_asking.answer = yes;
    g_asking.cv.notify_all();
}

// A listen is over (heard, or it couldn't listen): earbuds whose button began it
// stop showing it (+BVRA: 0). After any other listen it does nothing.
static void listenEnded() {
    if (g_xbus) g_xbus->Call("com.freebsdx.Audio", static_cast<uint32_t>(AudioOpcode::VoiceRecognitionOff), {},
                             [](const XBusMessage&) {});
}

#ifdef ASSISTANT_VOICE
// Why the desktop didn't give the microphone (AudioInputReply::status_).
static std::string microphoneProblem(uint32_t status) {
    switch (static_cast<AudioInputStatus>(status)) {
    case AudioInputStatus::Blocked:  return tr("The microphone is blocked (Privacy, in Settings).");
    case AudioInputStatus::Denied:   return tr("The Assistant isn't allowed to use the microphone (Privacy, in Settings).");
    case AudioInputStatus::NoDevice: return tr("There's no microphone to listen with.");
    case AudioInputStatus::Failed:   return tr("The microphone couldn't be opened.");
    case AudioInputStatus::Ok:       break;
    }
    return tr("The desktop didn't give the microphone (is it up to date?).");
}

// Asks the desktop for the microphone (the input in use: a headset's while one is
// connected): 16 kHz mono, or what it gives. On the UI thread, `got(fd, reply)`:
// fd is -1 when it wasn't given, and reply.status_ says why.
static void openMicrophone(std::function<void(int, AudioInputReply)> got) {
    if (!g_xbus) { got(-1, AudioInputReply{4}); return; }
    AudioInputRequest req{};
    req.sample_rate_ = Voice::kSampleRate;
    req.channels_ = 1;
    g_xbus->Call("com.freebsdx.Audio", static_cast<uint32_t>(AudioOpcode::OpenInput),
                 {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                 [got = std::move(got)](const XBusMessage& m) {
        AudioInputReply r{};
        std::memcpy(&r, m.payload_, sizeof(r));
        int fd = g_xbus ? g_xbus->takeIncomingFd().release() : -1;
        if (r.status_ != static_cast<uint32_t>(AudioInputStatus::Ok) || fd < 0) {
            if (fd >= 0) ::close(fd);
            if (r.status_ == static_cast<uint32_t>(AudioInputStatus::Ok)) r.status_ = 99;   // (an older desktop)
            fd = -1;
        }
        XApplication::post([got, fd, r] { got(fd, r); });
    });
}
#endif

int main(int argc, char* argv[]) {
    bool listen_at_start = false;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--open" && std::string(argv[i + 1]) == "listen") listen_at_start = true;

    // Everything that needs the filesystem, a device or TLS set-up happens
    // before the sandbox starts in XApplication::Run.
    prepareHttp();
    openStore();
#ifdef ASSISTANT_VOICE
    static Voice voice;
    voice.prepare(storeDir());
#endif

    static Conversation convo;
    static Settings settings = loadSettings();
    ::tzset();   // (the zone file can't be read in the sandbox)

    // Conversations kept between runs (chats.json), and the one on screen.
    static ChatLog chats;
    {
        std::string text;
        if (storeRead("chats.json", text)) chats.load(text);
    }
    static Chat current;
    auto save_chats = [] { return storeWrite("chats.json", chats.dump()); };

    const Color kBg{0.10f, 0.11f, 0.15f, 1.0f};
    const Color kPanel{0.14f, 0.15f, 0.21f, 1.0f};
    const Color kAccent{0.30f, 0.42f, 0.85f, 1.0f};
    const Color kDim{0.60f, 0.63f, 0.75f, 1.0f};
    const Color kWhite{1.0f, 1.0f, 1.0f, 1.0f};

    // ── Transcript ────────────────────────────────────────────────────────────
    auto transcript = std::make_shared<MultilineTextInputWidget>("");
    transcript->setFontSize(14.0f);
    transcript->setPlaceholder(tr("Ask anything. For example: \"What's the weather?\", "
                                  "\"Add lunch with Sam tomorrow at 12:30\", \"Find my notes about the router\"."));
    // Read-only: it can be selected and copied from, not typed into. Text added at
    // the end keeps a selection, and follows only when scrolled to the bottom.
    transcript->setReadOnly(true);
    // No box of its own: the chat is the window's, however long (a box as tall as its
    // text showed as a strip with the light theme's white).
    transcript->setBackgroundColor(fbx::xkit::kTransparent);
    transcript->setPadding(12.0f);
    // ("You" and "Assistant" are kept in English in the chat, and shown in the desktop's language.)
    auto line_of = [](const Turn& t) {
        if (t.who.empty()) return t.text;
        return (t.who == "You" || t.who == "Assistant" ? tr(t.who) : t.who) + ": " + t.text;
    };
    auto append = [transcript, line_of](const std::string& who, const std::string& text) {
        current.turns.push_back({who, text});
        const std::string line = line_of(current.turns.back());
        transcript->appendText(transcript->text().empty() ? line : "\n\n" + line);
    };
    auto more_text = [transcript](const std::string& more) {
        if (!current.turns.empty()) current.turns.back().text += more;
        transcript->appendText(more);
    };
    // On screen: the chat's turns again.
    auto show_turns = [transcript, line_of] {
        std::string all;
        for (const Turn& t : current.turns) all += (all.empty() ? "" : "\n\n") + line_of(t);
        transcript->setText(all);
    };
    // A new chat (the one before stays in the list).
    auto clear_transcript = [transcript] {
        current = Chat{};
        transcript->setText("");
    };
    // After each answer (or a stop): this chat, as it stands, at the top of the list.
    auto keep_chat = [save_chats] {
        const auto first = std::find_if(current.turns.begin(), current.turns.end(), [](const Turn& t) { return t.who == "You"; });
        if (first == current.turns.end()) return true;
        if (current.id.empty())
            current.id = newChatId(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::system_clock::now().time_since_epoch()).count());
        current.title = chatTitle(first->text);
        current.updated = nowSeconds();
        const ServerConfig c = convo.config();
        current.server = c.id;
        current.protocol = c.protocol;
        current.messages = convo.history();
        chats.put(current);
        return save_chats();
    };
    auto transcript_scroll = std::make_shared<ScrollViewWidget>(transcript);
    transcript_scroll->setFlexGrow(1.0f);

    auto status = std::make_shared<TextWidget>("", 12.0f);
    status->setColor(kDim);
    auto server_lbl = std::make_shared<TextWidget>("", 12.0f);
    server_lbl->setColor(kDim);

    // Talk to what the settings say; false (and why, in the status line) if they're incomplete.
    auto apply_settings = [status, server_lbl, clear_transcript](bool announce) {
        ServerConfig c;
        std::string why;
        if (!resolve(settings, c, why)) {
            server_lbl->setText(tr(presetFor(settings.server).label));
            status->setText(why);
            return false;
        }
        const bool restarted = convo.configure(c);
        // For a model on this PC, what it should read at login (see localWarmup).
        if (const std::string warmup = localWarmup(c); !warmup.empty()) {
            std::string old;
            if (!storeRead("local-warmup.json", old) || old != warmup) (void)storeWrite("local-warmup.json", warmup);
        } else {
            (void)storeRemove("local-warmup.json");
        }
        server_lbl->setText(tr(presetFor(c.id).label) + " · " + shortModel(c));
        showName(settings.name);
        if (restarted) clear_transcript();
        if (announce)
            status->setText(restarted ? trf("Switched to {0}: a new chat begins.", {tr(presetFor(c.id).label)})
                                      : trf("Next answers come from {0} ({1}).", {c.speaker == "Assistant" ? tr("Assistant") : c.speaker,
                                                                                    shortModel(c)}));
        return true;
    };

    // ── Input row ─────────────────────────────────────────────────────────────
    // A text field as tall as the buttons and menus beside it, with room around its words
    // (without, in the light theme it was a thin white strip above its label's line).
    const auto field = [](TextInputWidget& f) {
        f.setPadding(8.0f);
        f.setBorderRadius(fbx::xkit::radius::control);
        f.setFixedSize(0, 34.0f);   // (as wide as the row gives it)
    };
    auto input = std::make_shared<TextInputWidget>("");
    field(*input);
    input->setPlaceholder(tr("Ask the assistant…"));
    input->setFlexGrow(1.0f);
    input->setAutofocus(true);

    auto send_btn = std::make_shared<ButtonWidget>(tr("Send"));
    send_btn->setPadding(8.0f);
    send_btn->setBackgroundColor(kAccent);
    send_btn->setColor(kWhite);

    // A file added to the next question: chosen in the desktop's file chooser (or
    // dropped from Files), its text goes with the question. Choosing it is the yes.
    auto added = std::make_shared<std::optional<FileText>>();
    auto added_label = std::make_shared<TextWidget>("", 13.0f);
    added_label->setFlexGrow(1.0f);
    auto added_row = std::make_shared<FlexRow>();
    auto remove_btn = std::make_shared<ButtonWidget>(tr("Remove"), [added, added_row] {
        added->reset();
        added_row->setVisibility(false);
        added_row->setPadding(0);
        XApplication::requestFrame();
    });
    remove_btn->setPadding(8.0f);
    remove_btn->setAccessibilityLabel(tr("Remove the added file"));
    added_row->setGap(8.0f);
    added_row->setPadding(0);   // 12.0f while shown
    added_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    added_row->setBackgroundColor(kPanel);
    added_row->addChild(added_label);
    added_row->addChild(remove_btn);
    added_row->setVisibility(false);
    auto take_file = [added, added_label, added_row, status, input](FileText t) {
        if (!t.error.empty()) { status->setText(t.error); return; }
        added_label->setText(trf("Added to your next question: {0} ({1})", {t.shown, sizeShown(t.size)}));
        *added = std::move(t);
        added_row->setPadding(12.0f);
        added_row->setVisibility(true);
        status->setText("");
        input->focus();
        XApplication::requestFrame();
    };
    auto add_btn = std::make_shared<ButtonWidget>(tr("Add file"), [take_file, status] {
        auto* bus = XApplication::getBus();
        if (!bus || convo.busy()) return;
        const bool here = isLocalHost(convo.config().url.host);
        XFileDialog::pickToOpen(*bus, tr("Add a file to your question"), "", [take_file, status, here](XFileDialog::Picked p) {
            if (p.cancelled) return;
            if (!p.fd) {
                const std::string why = trf("That file couldn't be opened: {0}.", {p.error});
                XApplication::post([status, why] { status->setText(why); });
                return;
            }
            FileText t = fileText(p.fd.get(), p.path, here);
            XApplication::post([take_file, t] { take_file(t); });
        });
    });
    add_btn->setPadding(8.0f);
    add_btn->setAccessibilityLabel(tr("Add a file to your question"));
    g_dropped = [take_file, status](const std::string& path) {
        if (convo.busy()) return;
        if (auto fd = XApplication::takeDroppedFile()) {
            take_file(fileText(fd.get(), path, isLocalHost(convo.config().url.host)));
        } else {
            status->setText(tr("That file can't be added from there: use Add file."));
        }
    };

    // While an answer is being written, Stop is where Send was (and Esc does it too).
    auto stop_btn = std::make_shared<ButtonWidget>(tr("Stop"), [] {
        cancelFollowUp();
        answerAsk(false);
        convo.cancel();
        g_speaker.stop();
    });
    stop_btn->setPadding(8.0f);
    stop_btn->setVisibility(false);
    stop_btn->setAccessibilityLabel(tr("Stop the answer"));

    // Reading aloud, as the answer is written; Stop (and Esc) stay until it's done.
    const std::string reading = tr("Reading the answer aloud… (Stop or Esc stops it)");
    auto speak_start = [status, stop_btn, reading](std::shared_ptr<std::string> problem) {
        Url where;
        std::string why;
        if (!parseUrl(settings.voice_server.empty() ? defaultVoiceServer() : settings.voice_server, where, why)) {
            *problem = trf("The voice helper's address isn't right: {0}", {tr(why)});
            return false;
        }
        g_speaker.start(where,
            [status, problem](const std::string& what) {
                XApplication::post([status, problem, what] { *problem = what; status->setText(what); });
            },
            [status, stop_btn, reading, problem] {
                XApplication::post([status, stop_btn, reading, problem] {
                    if (g_speaker.speaking()) return;   // (saying the next answer already)
                    if (status->text() == reading) status->setText("");
                    if (!convo.busy()) stop_btn->setVisibility(false);
                    // All said (not stopped, nothing wrong): listen for more.
                    if (std::exchange(g_follow_up, false) && problem->empty() && !convo.busy() && g_listen_more)
                        g_listen_more();
                    XApplication::requestFrame();
                });
            });
        return true;
    };

    auto send = [input, append, more_text, keep_chat, status, send_btn, stop_btn, speak_start, reading, added,
                 added_row] {
        std::string text = trim(input->text());
        const bool by_voice = std::exchange(g_by_voice, false);
        if ((text.empty() && !added->has_value()) || convo.busy()) return;
        if (!convo.configured()) { status->setText(tr("Choose an AI server first: press Settings.")); return; }
        if (text.empty()) text = "Sum up this file.";
        g_speaker.stop();   // a new question: the last answer has been heard enough
        input->setText("");
        std::string file;
        if (added->has_value()) {
            append("You", text + "\n" + trf("(Added: {0})", {(*added)->shown}));
            file = (*added)->block;
            added->reset();
            added_row->setVisibility(false);
            added_row->setPadding(0);
        } else {
            append("You", text);
        }
        status->setText(tr("Thinking…"));
        send_btn->setVisibility(false);
        stop_btn->setVisibility(true);
        // The answer's words go to the speaker as they come (what it says before
        // using a tool, too), when it's to be read aloud.
        const bool aloud = wantsSpoken(settings.speak, by_voice);
        cancelFollowUp();   // (one coming for the last answer: this question is newer)
        g_follow_up = aloud && by_voice && settings.follow_up;
        const std::string speaker = convo.config().speaker;
        auto theirs = std::make_shared<bool>(false);        // the words coming are the answer's
        auto problem = std::make_shared<std::string>();     // why it couldn't be read aloud
        auto hear = [aloud, theirs, problem, speak_start](const std::string& words, bool new_part) {
            if (!aloud || !*theirs || !problem->empty()) return;
            if (!g_speaker.started()) {
                if (!speak_start(problem)) return;
            } else if (new_part) {
                g_speaker.add("\n");
            }
            g_speaker.add(words);
        };
        convo.ask(text, Callbacks{
            [append, status, theirs, speaker, hear](const std::string& who, const std::string& said) {
                *theirs = who == speaker;
                hear(said, true);
                append(who, said);
                status->setText(tr("Thinking…"));
            },
            [more_text, hear](const std::string& more) { hear(more, false); more_text(more); },
            [status](const std::string& s) { status->setText(s); },
            [status, send_btn, stop_btn, keep_chat, problem, reading] {
                if (status->text().ends_with("…")) status->setText("");
                send_btn->setVisibility(true);
                stop_btn->setVisibility(false);
                if (convo.cancelled()) g_speaker.stop();
                else if (g_speaker.started()) g_speaker.finish();
                if (!keep_chat()) status->setText(tr("This chat couldn't be saved."));
                else if (!problem->empty()) status->setText(*problem);
                else if (g_speaker.speaking()) {
                    status->setText(reading);
                    stop_btn->setVisibility(true);
                }
            },
        }, file);
    };
    input->setOnSubmit([send](const std::string&) { send(); });
    send_btn->setOnPressed(send);

#ifdef ASSISTANT_VOICE
    // ── Voice: press to talk, press again when done ───────────────────────────
    auto speak_label = std::make_shared<TextWidget>(tr("Speak"), 13.0f);
    auto speak_btn = std::make_shared<ButtonWidget>(speak_label);
    speak_btn->setPadding(8.0f);
    auto finish_ptr = std::make_shared<std::function<void()>>();
    *finish_ptr = [input, status, speak_label, send] {
        speak_label->setText(tr("Speak"));
        listenEnded();
        status->setText(tr("Turning speech into text…"));
        voice.stopAndTranscribe([input, status, send](std::string text, std::string error) {
            XApplication::post([input, status, send, text = std::move(text), error = std::move(error)] {
                const bool more = std::exchange(g_listening_more, false);
                // Listening for more: nobody said anything, or "that's all": it just ends.
                if (more && error == kHeardNobody) { status->setText(""); return; }
                if (!error.empty()) { status->setText(error); return; }
                if (more && endsConversation(text)) { status->setText(tr("OK.")); return; }
                status->setText("");
                input->setText(text);
                g_by_voice = true;
                send();
            });
        });
    };
    g_listen = [status, speak_label, finish_ptr](bool more) {
        if (voice.recording()) { (*finish_ptr)(); return; }
        if (!more) cancelFollowUp();   // asked for: not one on its way as well
        g_listening_more = more;
        if (convo.busy()) { listenEnded(); return; }
        g_speaker.stop();   // not while it's talking: the microphone would hear it
        if (!voice.available()) { status->setText(voice.unavailableReason()); listenEnded(); return; }
        // The desktop's microphone switch wins: don't listen while it's off.
        if (!g_xbus) return;
        g_xbus->Call("com.freebsdx.MicMute", static_cast<uint32_t>(MicMuteOpcode::GetState), {},
            [status, speak_label, finish_ptr, more](const XBusMessage& r) {
                MicMuteState st{};
                std::memcpy(&st, r.payload_, sizeof(st));
                const bool muted = st.muted_ != 0;
                XApplication::post([muted, status, speak_label, finish_ptr, more] {
                    if (muted) { status->setText(tr("The microphone is muted (Quick Settings).")); listenEnded(); return; }
                    // When they stop talking (or at the limit) it stops by itself:
                    // carry on as if Done was pressed.
                    const auto stopped = [speak_label, finish_ptr] {
                        XApplication::post([speak_label, finish_ptr] {
                            if (speak_label->text() == tr("Done")) (*finish_ptr)();
                        });
                    };
                    voice.setLanguage(Translator::global().language());   // the desktop's: quicker than guessing
                    openMicrophone([status, speak_label, stopped, more](int fd, AudioInputReply r) {
                        if (fd < 0) { status->setText(microphoneProblem(r.status_)); listenEnded(); return; }
                        // (A follow-up waits less for someone to start: they've just heard the answer.)
                        if (!voice.start(fd, static_cast<int>(r.sample_rate_), static_cast<int>(r.channels_), stopped,
                                         more ? kFollowUpWait : 0)) {
                            status->setText(tr("Couldn't start listening."));
                            listenEnded();
                            return;
                        }
                        speak_label->setText(tr("Done"));
                        const std::string name(r.name_, strnlen(r.name_, sizeof(r.name_)));
                        const std::string on = name.empty() ? "" : " (" + name + ")";
                        status->setText(more ? trf("Listening for more{0}… say “that's all” to finish.", {on})
                                             : trf("Listening{0}… it stops when you pause (or press Done).", {on}));
                    });
                });
            });
    };
    speak_btn->setOnPressed([] { g_listen(false); });
    // The cue, a moment for the answer's last sound to leave the speakers (and
    // earbuds, which lag), then listening for more. Anything asked meanwhile wins.
    g_listen_more = [] {
        const uint64_t turn = ++g_follow_turn;
        if (g_player) (void)g_player->play(listenCue());
        std::thread([turn] {
            std::this_thread::sleep_for(std::chrono::milliseconds(kFollowUpPause));
            XApplication::post([turn] {
                if (turn != g_follow_turn || convo.busy() || g_speaker.speaking() || voice.recording()) return;
                g_listen(true);
            });
        }).detach();
    };
#else
    // Built without voice: Super+H still opens it, and it says why it can't listen.
    g_listen = [status](bool) {
        status->setText(tr("Voice isn't in this build: it needs whisper.cpp (see the Assistant's README)."));
        listenEnded();
    };
#endif

    auto input_row = std::make_shared<FlexRow>();
    input_row->setGap(8.0f);
    input_row->setPadding(12.0f);
    input_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    input_row->addChild(input);
    input_row->addChild(add_btn);
#ifdef ASSISTANT_VOICE
    input_row->addChild(speak_btn);
#endif
    input_row->addChild(send_btn);
    input_row->addChild(stop_btn);

    // ── Settings panel (hidden until asked for) ───────────────────────────────
    auto settings_shown = std::make_shared<bool>(false);
    auto rebuild = std::make_shared<std::function<void()>>();
    auto editing = std::make_shared<std::string>(settings.server);   // the server shown in the panel

    auto url_input = std::make_shared<TextInputWidget>("");
    field(*url_input);
    url_input->setBackgroundColor(ThemeRole::Background);   // (on the panel: the window's colour, or it can't be seen)
    url_input->setFlexGrow(1.0f);
    auto model_input = std::make_shared<TextInputWidget>("");
    field(*model_input);
    model_input->setBackgroundColor(ThemeRole::Background);   // (on the panel: the window's colour, or it can't be seen)
    model_input->setFlexGrow(1.0f);
    auto key_input = std::make_shared<TextInputWidget>("");
    field(*key_input);
    key_input->setBackgroundColor(ThemeRole::Background);   // (on the panel: the window's colour, or it can't be seen)
    key_input->setPasswordMode(true);
    key_input->setFlexGrow(1.0f);
    auto name_input = std::make_shared<TextInputWidget>("");
    field(*name_input);
    name_input->setBackgroundColor(ThemeRole::Background);   // (on the panel: the window's colour, or it can't be seen)   // what you call it (for every server)
    name_input->setPlaceholder(tr("Assistant (or the server's own name)"));
    name_input->setFlexGrow(1.0f);
    static const char* const kSpeakIds[] = {"off", "voice", "always"};
    auto speak_pick = std::make_shared<DropdownWidget>(
        std::vector<std::string>{tr("Off"), tr("When I ask by voice"), tr("Always")}, 0);
    speak_pick->setFlexGrow(1.0f);
    // After a spoken answer to a spoken question: listen for more (hands-free), or not.
    static auto follow_pick = std::make_shared<DropdownWidget>(
        std::vector<std::string>{tr("Listen for more after answering aloud"), tr("Off")}, 0);
    follow_pick->setFlexGrow(1.0f);
    std::vector<std::string> claude_labels;
    for (const ClaudeModel& m : claudeModels()) claude_labels.emplace_back(tr(m.label));
    auto claude_pick = std::make_shared<DropdownWidget>(std::move(claude_labels), 0);
    claude_pick->setFlexGrow(1.0f);

    // Fill the fields with what's kept for `id`.
    auto load_fields = [url_input, model_input, key_input, claude_pick](const std::string& id) {
        const Preset& p = presetFor(id);
        const ServerSettings e = settings.get(id);
        url_input->setText(e.url.empty() ? p.base_url : e.url);
        url_input->setPlaceholder(p.base_url[0] ? std::string(p.base_url) : tr("https://… or http://localhost:port/v1"));
        model_input->setText(e.model);
        model_input->setPlaceholder(tr(p.model_hint));
        key_input->setText(e.key);
        key_input->setPlaceholder(tr(p.key_hint));
        int sel = 0;
        for (size_t i = 0; i < claudeModels().size(); ++i)
            if (e.model == claudeModels()[i].id) sel = static_cast<int>(i);
        claude_pick->setSelected(sel);
    };

    std::vector<std::string> server_labels;
    int server_index = 0;
    for (size_t i = 0; i < presets().size(); ++i) {
        server_labels.emplace_back(tr(presets()[i].label));
        if (settings.server == presets()[i].id) server_index = static_cast<int>(i);
    }
    auto server_pick = std::make_shared<DropdownWidget>(std::move(server_labels), server_index,
        [editing, load_fields, rebuild](int i) {
            if (i < 0 || static_cast<size_t>(i) >= presets().size()) return;
            *editing = presets()[static_cast<size_t>(i)].id;
            load_fields(*editing);
            (*rebuild)();   // Claude's model list, or a name field
        });
    server_pick->setFlexGrow(1.0f);

    auto save_settings = [editing, url_input, model_input, key_input, name_input, claude_pick, speak_pick, status,
                          settings_shown, rebuild, apply_settings] {
        if (convo.busy()) { status->setText(tr("Wait for the answer (or press Stop) before changing the server.")); return; }
        const Preset& p = presetFor(*editing);
        ServerSettings e;
        const std::string url = trim(url_input->text());
        if (url != p.base_url) {   // a preset's own address isn't kept: it can change with an update
            Url parsed;
            std::string why;
            if (!parseUrl(url, parsed, why)) { status->setText(why); return; }
            e.url = url;
        }
        e.key = trim(key_input->text());
        if (*editing == "anthropic") {
            const int i = claude_pick->selected();
            e.model = claudeModels()[static_cast<size_t>(i >= 0 && static_cast<size_t>(i) < claudeModels().size() ? i : 0)].id;
        } else {
            e.model = trim(model_input->text());
        }
        settings.server = p.id;
        settings.of(p.id) = e;
        settings.name = cleanName(name_input->text());
        const int sp = speak_pick->selected();
        settings.speak = kSpeakIds[sp >= 0 && sp < 3 ? sp : 0];
        settings.follow_up = follow_pick->selected() != 1;
        if (!settings.follow_up) cancelFollowUp();
        if (settings.speak == "off") g_speaker.stop();
        const bool saved = saveSettings(settings);
        if (apply_settings(true)) {
            *settings_shown = false;
            (*rebuild)();
        }
        if (!saved) status->setText(tr("Settings work for now, but couldn't be saved."));
    };

    auto label = [kDim](const std::string& text) {
        auto t = std::make_shared<TextWidget>(text, 12.0f);
        t->setColor(kDim);
        return std::make_shared<ContainerWidget>(70.0f, 24.0f, t);   // the fields line up
    };
    auto row = [](std::shared_ptr<Widget> a, std::shared_ptr<Widget> b) {
        auto r = std::make_shared<FlexRow>();
        r->setGap(8.0f);
        r->setCrossAxisAlignment(CrossAxisAlignment::Center);
        r->addChild(std::move(a));
        r->addChild(std::move(b));
        return r;
    };
    auto settings_panel = std::make_shared<FlexColumn>();
    settings_panel->setGap(8.0f);
    settings_panel->setPadding(12.0f);
    settings_panel->setBackgroundColor(kPanel);
    auto note = std::make_shared<TextWidget>(
        tr("The first time the Assistant connects to a server, the desktop asks you to allow it."), 11.0f);
    note->setColor(kDim);
    auto save_btn = std::make_shared<ButtonWidget>(tr("Save"), save_settings);
    save_btn->setPadding(6.0f);
    save_btn->setBackgroundColor(kAccent);
    save_btn->setColor(kWhite);
    auto cancel_btn = std::make_shared<ButtonWidget>(tr("Cancel"), [settings_shown, rebuild] {
        *settings_shown = false;
        (*rebuild)();
    });
    cancel_btn->setPadding(6.0f);
    auto buttons = std::make_shared<FlexRow>();
    buttons->setGap(8.0f);
    auto grow = std::make_shared<Spacer>(1, 1);
    grow->setFlexGrow(1.0f);
    buttons->addChild(note);
    buttons->addChild(grow);
    buttons->addChild(cancel_btn);
    buttons->addChild(save_btn);

    auto build_panel = [settings_panel, editing, server_pick, url_input, model_input, key_input, name_input, claude_pick,
                        speak_pick, buttons, label, row] {
        settings_panel->clearChildren();
        settings_panel->addChild(row(label(tr("Name")), name_input));
        settings_panel->addChild(row(label(tr("Read aloud")), speak_pick));
        settings_panel->addChild(row(label(tr("Follow-ups")), follow_pick));
        settings_panel->addChild(row(label(tr("Server")), server_pick));
        settings_panel->addChild(row(label(tr("Address")), url_input));
        settings_panel->addChild(row(label(tr("Model")), *editing == "anthropic" ? std::static_pointer_cast<Widget>(claude_pick)
                                                                               : std::static_pointer_cast<Widget>(model_input)));
        settings_panel->addChild(row(label(tr("Key")), key_input));
        settings_panel->addChild(buttons);
    };

    // ── Header ────────────────────────────────────────────────────────────────
    auto title = std::make_shared<TextWidget>(settings.name.empty() ? tr("Assistant") : settings.name, 16.0f);
    g_title = title;
    title->setFontWeight(600);
    title->setColor(kWhite);
    auto spacer = std::make_shared<Spacer>(1, 1);
    spacer->setFlexGrow(1.0f);
    auto chats_shown = std::make_shared<bool>(false);
    auto new_btn = std::make_shared<ButtonWidget>(tr("New chat"), [clear_transcript, status, chats_shown, rebuild] {
        if (convo.busy()) return;
        convo.clear();
        clear_transcript();
        status->setText("");
        if (*chats_shown) { *chats_shown = false; (*rebuild)(); }
    });
    new_btn->setPadding(6.0f);

    // ── Chats: the ones kept, newest first ────────────────────────────────────
    auto chats_col = std::make_shared<FlexColumn>();
    chats_col->setGap(6.0f);
    chats_col->setPadding(12.0f);
    chats_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    auto chats_scroll = std::make_shared<ScrollViewWidget>(chats_col);
    chats_scroll->setFlexGrow(1.0f);
    auto fill_chats = std::make_shared<std::function<void()>>();
    // Back to a kept chat: on screen as it was, and the server carries on from it.
    auto open_chat = [chats_shown, rebuild, show_turns, status](const std::string& id) {
        const Chat* c = chats.find(id);
        if (!c || convo.busy()) return;
        current = *c;
        const ServerConfig now = convo.config();
        // Another way of speaking than it was with: the words alone.
        (void)convo.restore(now.protocol == c->protocol ? c->messages : plainMessages(c->turns));
        show_turns();
        status->setText(c->server == now.id ? "" : trf("Carrying on with {0}.", {now.speaker == "Assistant" ? tr("Assistant") : now.speaker}));
        *chats_shown = false;
        (*rebuild)();
    };
    *fill_chats = [chats_col, kDim, kWhite, kPanel, open_chat, fill_chats, save_chats, status, clear_transcript] {
        chats_col->clearChildren();
        const auto heading = [&](const std::string& text) {
            auto h = std::make_shared<TextWidget>(text, 15.0f);
            h->setFontWeight(600);
            h->setColor(kWhite);
            chats_col->addChild(h);
        };
        // What it was asked to remember (memory.h), each with its own Delete.
        heading(tr("Remembered"));
        const auto kept = memories();
        if (kept.empty()) {
            auto none = std::make_shared<TextWidget>(
                tr("Nothing yet. Say “Remember …” (“… 기억해 줘”) and it's kept here, on this computer only."), 13.0f);
            none->setColor(kDim);
            chats_col->addChild(none);
        }
        for (const Memory& m : kept) {
            auto text = std::make_shared<TextWidget>(m.text, 14.0f);
            text->setColor(kWhite);
            auto when = std::make_shared<TextWidget>(m.added, 12.0f);
            when->setColor(kDim);
            auto grow = std::make_shared<Spacer>(1, 1);
            grow->setFlexGrow(1.0f);
            auto del = std::make_shared<ButtonWidget>(tr("Forget"), [id = m.id, fill_chats, status] {
                if (!forgetMemory(id) || !memoriesSaved()) status->setText(tr("Couldn't save what it remembers."));
                (*fill_chats)();
            });
            del->setPadding(8.0f);
            del->setAccessibilityLabel(trf("Forget: {0}", {m.text}));
            auto note = std::make_shared<FlexRow>();   // (as a chat's line: across, on the panel)
            note->setGap(8.0f);
            note->setPadding(8.0f);
            note->setCrossAxisAlignment(CrossAxisAlignment::Center);
            note->setBackgroundColor(kPanel);
            note->setFlexGrow(1.0f);
            note->addChild(text);
            note->addChild(grow);
            note->addChild(when);
            auto line = std::make_shared<FlexRow>();
            line->setGap(6.0f);
            line->setCrossAxisAlignment(CrossAxisAlignment::Center);
            line->addChild(note);
            line->addChild(del);
            chats_col->addChild(line);
        }
        if (kept.size() > 1) {
            auto all = std::make_shared<ButtonWidget>(tr("Forget everything"), [fill_chats, status] {
                forgetAll();
                if (!memoriesSaved()) status->setText(tr("Couldn't save what it remembers."));
                (*fill_chats)();
            });
            all->setPadding(6.0f);
            auto row_all = std::make_shared<FlexRow>();
            auto grow = std::make_shared<Spacer>(1, 1);
            grow->setFlexGrow(1.0f);
            row_all->addChild(grow);
            row_all->addChild(all);
            chats_col->addChild(row_all);
        }
        chats_col->addChild(std::make_shared<Spacer>(1, 8));
        heading(tr("Chats"));
        if (chats.chats().empty()) {
            auto none = std::make_shared<TextWidget>(tr("No chats yet. They're kept here, on this computer only."), 13.0f);
            none->setColor(kDim);
            chats_col->addChild(none);
            return;
        }
        for (const Chat& c : chats.chats()) {
            auto title = std::make_shared<TextWidget>(c.title, 14.0f);
            title->setColor(kWhite);
            auto when = std::make_shared<TextWidget>(whenText(c.updated), 12.0f);
            when->setColor(kDim);
            auto text = std::make_shared<FlexRow>();
            text->setGap(8.0f);
            text->setCrossAxisAlignment(CrossAxisAlignment::Center);
            auto grow = std::make_shared<Spacer>(1, 1);
            grow->setFlexGrow(1.0f);
            text->addChild(title);
            text->addChild(grow);
            text->addChild(when);
            auto open = std::make_shared<ButtonWidget>(text, [open_chat, id = c.id] { open_chat(id); });
            open->setPadding(8.0f);
            open->setBackgroundColor(kPanel);
            open->setFlexGrow(1.0f);
            open->setAccessibilityLabel(trf("Open: {0}", {c.title}));
            auto del = std::make_shared<ButtonWidget>(tr("Delete"), [id = c.id, fill_chats, save_chats, status, clear_transcript] {
                if (convo.busy()) return;
                if (current.id == id) { convo.clear(); clear_transcript(); }   // (it's gone from the screen too)
                if (chats.remove(id) && !save_chats()) status->setText("Couldn't save the list.");
                (*fill_chats)();
            });
            del->setPadding(8.0f);
            del->setAccessibilityLabel(trf("Delete: {0}", {c.title}));
            auto line = std::make_shared<FlexRow>();
            line->setGap(6.0f);
            line->setCrossAxisAlignment(CrossAxisAlignment::Center);
            line->addChild(open);
            line->addChild(del);
            chats_col->addChild(line);
        }
        auto all = std::make_shared<ButtonWidget>(tr("Delete all chats"), [fill_chats, save_chats, status, clear_transcript] {
            if (convo.busy()) return;
            chats.clear();
            convo.clear();
            clear_transcript();
            if (!save_chats()) status->setText("Couldn't save the list.");
            (*fill_chats)();
        });
        all->setPadding(6.0f);
        auto row_all = std::make_shared<FlexRow>();
        auto grow = std::make_shared<Spacer>(1, 1);
        grow->setFlexGrow(1.0f);
        row_all->addChild(grow);
        row_all->addChild(all);
        chats_col->addChild(row_all);
    };
    auto chats_btn = std::make_shared<ButtonWidget>(tr("Chats"), [chats_shown, settings_shown, rebuild, fill_chats] {
        *chats_shown = !*chats_shown;
        if (*chats_shown) { *settings_shown = false; (*fill_chats)(); }
        (*rebuild)();
    });
    chats_btn->setPadding(6.0f);
    auto settings_btn = std::make_shared<ButtonWidget>(tr("Settings"), [settings_shown, chats_shown, rebuild, editing, server_pick,
                                                                    load_fields, name_input, speak_pick] {
        *settings_shown = !*settings_shown;
        if (*settings_shown) *chats_shown = false;
        if (*settings_shown) {   // start from what's in use
            *editing = settings.server;
            for (size_t i = 0; i < presets().size(); ++i)
                if (settings.server == presets()[i].id) server_pick->setSelected(static_cast<int>(i));
            load_fields(*editing);
            name_input->setText(settings.name);
            speak_pick->setSelected(settings.speak == "always" ? 2 : settings.speak == "voice" ? 1 : 0);
            follow_pick->setSelected(settings.follow_up ? 0 : 1);
        }
        (*rebuild)();
    });
    settings_btn->setPadding(6.0f);
    auto header = std::make_shared<FlexRow>();
    header->setPadding(12.0f);
    header->setGap(8.0f);
    header->setCrossAxisAlignment(CrossAxisAlignment::Center);
    header->setBackgroundColor(kPanel);
    header->addChild(title);
    header->addChild(server_lbl);
    header->addChild(spacer);
    header->addChild(chats_btn);
    header->addChild(new_btn);
    header->addChild(settings_btn);

    // A row, not a ContainerWidget: a container's padding didn't move its text off
    // the window's edge (layout-audit).
    auto status_row = std::make_shared<FlexRow>();
    status_row->setPadding(12.0f);
    status_row->addChild(status);

    // ── Asking first: what the AI would change, and Allow / Don't Allow ───────
    auto ask_label = std::make_shared<TextWidget>("", 14.0f);
    ask_label->setColor(kWhite);
    ask_label->setFlexGrow(1.0f);
    auto allow_btn = std::make_shared<ButtonWidget>(tr("Allow"), [] { answerAsk(true); });
    allow_btn->setPadding(8.0f);
    allow_btn->setBackgroundColor(kAccent);
    allow_btn->setColor(kWhite);
    auto deny_btn = std::make_shared<ButtonWidget>(tr("Don't Allow"), [] { answerAsk(false); });
    deny_btn->setPadding(8.0f);
    auto ask_row = std::make_shared<FlexRow>();
    ask_row->setGap(8.0f);
    ask_row->setPadding(0);   // 12.0f while shown: hidden, padding still takes room
    ask_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    ask_row->setBackgroundColor(kPanel);
    ask_row->addChild(ask_label);
    ask_row->addChild(allow_btn);
    ask_row->addChild(deny_btn);
    ask_row->setVisibility(false);
    setAsk([ask_row, ask_label](const std::string& what) {
        {
            std::lock_guard l(g_asking.m);
            g_asking.waiting = true;
            g_asking.answer.reset();
        }
        const std::string question = trf("Let the Assistant {0}?", {what});
        XApplication::post([ask_row, ask_label, question] {
            ask_label->setText(question);
            ask_row->setPadding(12.0f);
            ask_row->setVisibility(true);
            XApplication::requestFrame();
        });
        bool yes;
        {
            std::unique_lock l(g_asking.m);
            g_asking.cv.wait(l, [] { return g_asking.answer.has_value(); });
            yes = *g_asking.answer;
            g_asking.waiting = false;
        }
        XApplication::post([ask_row] {
            ask_row->setVisibility(false);
            ask_row->setPadding(0);
            XApplication::requestFrame();
        });
        return yes;
    });

    auto root_col = std::make_shared<FlexColumn>();
    root_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);   // the header's band spans the window
    *rebuild = [root_col, header, settings_panel, settings_shown, build_panel, transcript_scroll, status_row, ask_row,
                added_row, input_row, chats_shown, chats_scroll] {
        root_col->clearChildren();
        root_col->addChild(header);
        if (*settings_shown) {
            build_panel();
            root_col->addChild(settings_panel);
        }
        root_col->addChild(*chats_shown ? std::static_pointer_cast<Widget>(chats_scroll)
                                        : std::static_pointer_cast<Widget>(transcript_scroll));
        root_col->addChild(status_row);
        root_col->addChild(ask_row);
        root_col->addChild(added_row);
        root_col->addChild(input_row);
    };
    if (!apply_settings(false)) {   // nothing usable yet: open Settings
        *settings_shown = true;
        load_fields(*editing);
    }
    (*rebuild)();

    auto root = std::make_shared<ContainerWidget>(root_col);
    root->setBackgroundColor(kBg);

    const char* sock = std::getenv("XBUS_SOCKET");
    const int ended = XApplication::Run(root, sock && *sock ? sock : "/tmp/freebsdx.sock", /*sandboxed=*/false,
                             /*is_shell=*/false,
        [listen_at_start](XBusClient& xbus) {
            g_xbus = &xbus;
            // Super+H: listening at once (or, already listening, done talking).
            XApplication::setOnOpen([](const std::string& what) {
                if (what == "listen" && g_listen) g_listen(false);
                else if (what.starts_with("ask:")) answerFromApp(what);   // (Settings' and Clock's answers)
            });
            if (listen_at_start) XApplication::post([] { if (g_listen) g_listen(false); });
            // A file dragged here from Files: added to the next question.
            XApplication::setOnDrop("text/uri-list", [](float, float, const std::string& data) {
                std::string p = data;
                if (p.starts_with("file://")) p = p.substr(7);
                while (!p.empty() && (p.back() == '\n' || p.back() == '\r' || p.back() == ' ')) p.pop_back();
                if (!p.empty() && g_dropped) g_dropped(p);
            });
            setToolBus(&xbus);
            g_player = std::make_unique<AudioPlayer>(xbus);
            g_speaker.setOutput(
                [](std::vector<int16_t> samples, std::function<bool()> still) {
                    XApplication::post([samples = std::move(samples), still = std::move(still)] {
                        if (still() && g_player) (void)g_player->play(samples);
                    });
                },
                [] { XApplication::post([] { if (g_player) g_player->stop(); }); });
            setStopped([] { return convo.cancelled(); });
            showName(settings.name);
            // Esc stops an answer being written, or being read aloud.
            XApplication::setOnShortcut([](const InputMessage& e) {
                if (e.type_ != InputEventType::KeyPress || e.value_b_ == 0 || e.value_a_ != 1) return false;
                if (!convo.busy() && !g_speaker.speaking()) return false;
                cancelFollowUp();
                answerAsk(false);
                convo.cancel();
                g_speaker.stop();
                return true;
            });
        });
#ifdef ASSISTANT_VOICE
    // Closed while it listened: the recording ends (and the microphone with it) before what
    // its thread uses goes.
    voice.cancel();
#endif
    return ended;
}
