// Assistant.xapp — ask an AI in plain words, typed or spoken. It can check the
// time and the weather, and read and write your notes and calendar.
//
// The person chooses the AI server in Settings: Claude, an OpenAI-style service
// (ChatGPT, Gemini), or a model on this computer (Ollama, llama.cpp). The desktop
// asks them once before the app may connect to each server.

#include "chat.h"
#include "http.h"
#include "servers.h"
#include "store.h"
#include "tools.h"
#ifdef ASSISTANT_VOICE
#include "voice.h"
#endif

#include <xkit/application.h>
#include <xkit/widget.h>
#include <xkit/xbus_client.h>
#include <shared/protocol.h>

#include <cstdlib>
#include <cstring>
#include <functional>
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

std::string shortModel(const ServerConfig& c) {
    for (const ClaudeModel& m : claudeModels())
        if (c.model == m.id) {
            std::string label = m.label;
            return label.substr(0, label.find(" —"));
        }
    return c.model;
}

}  // namespace

int main(int /*argc*/, char* /*argv*/[]) {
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

    const Color kBg{0.10f, 0.11f, 0.15f, 1.0f};
    const Color kPanel{0.14f, 0.15f, 0.21f, 1.0f};
    const Color kAccent{0.30f, 0.42f, 0.85f, 1.0f};
    const Color kDim{0.60f, 0.63f, 0.75f, 1.0f};
    const Color kWhite{1.0f, 1.0f, 1.0f, 1.0f};

    // ── Transcript ────────────────────────────────────────────────────────────
    auto transcript = std::make_shared<MultilineTextInputWidget>("");
    transcript->setFontSize(14.0f);
    transcript->setPlaceholder("Ask anything. For example: \"What's the weather?\", "
                               "\"Add lunch with Sam tomorrow at 12:30\", \"Find my notes about the router\".");
    // Read-only: it can be selected and copied from, not typed into. Text added at
    // the end keeps a selection, and follows only when scrolled to the bottom.
    transcript->setReadOnly(true);
    auto append = [transcript](const std::string& who, const std::string& text) {
        const std::string line = who.empty() ? text : who + ": " + text;
        transcript->appendText(transcript->text().empty() ? line : "\n\n" + line);
    };
    auto clear_transcript = [transcript] { transcript->setText(""); };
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
            server_lbl->setText(presetFor(settings.server).label);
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
        server_lbl->setText(std::string(presetFor(c.id).label) + " · " + shortModel(c));
        if (restarted) clear_transcript();
        if (announce)
            status->setText(restarted ? "Switched to " + std::string(presetFor(c.id).label) + ": a new chat begins."
                                      : "Next answers come from " + c.speaker + " (" + shortModel(c) + ").");
        return true;
    };

    // ── Input row ─────────────────────────────────────────────────────────────
    auto input = std::make_shared<TextInputWidget>("");
    input->setPlaceholder("Ask the assistant…");
    input->setFlexGrow(1.0f);
    input->setAutofocus(true);

    auto send_btn = std::make_shared<ButtonWidget>("Send");
    send_btn->setPadding(8.0f);
    send_btn->setBackgroundColor(kAccent);
    send_btn->setColor(kWhite);

    auto stop_btn = std::make_shared<ButtonWidget>("Stop", [] { convo.cancel(); });
    stop_btn->setPadding(8.0f);
    stop_btn->setEnabled(false);

    auto send = [input, append, transcript, status, send_btn, stop_btn] {
        std::string text = trim(input->text());
        if (text.empty() || convo.busy()) return;
        if (!convo.configured()) { status->setText("Choose an AI server first: press Settings."); return; }
        input->setText("");
        append("You", text);
        status->setText("Thinking…");
        send_btn->setEnabled(false);
        stop_btn->setEnabled(true);
        convo.ask(text, Callbacks{
            [append, status](const std::string& who, const std::string& said) { append(who, said); status->setText("Thinking…"); },
            [transcript](const std::string& more) { transcript->appendText(more); },
            [status](const std::string& s) { status->setText(s); },
            [status, send_btn, stop_btn] {
                if (status->text().ends_with("…")) status->setText("");
                send_btn->setEnabled(true);
                stop_btn->setEnabled(false);
            },
        });
    };
    input->setOnSubmit([send](const std::string&) { send(); });
    send_btn->setOnPressed(send);

#ifdef ASSISTANT_VOICE
    // ── Voice: press to talk, press again when done ───────────────────────────
    auto speak_label = std::make_shared<TextWidget>("Speak", 13.0f);
    auto speak_btn = std::make_shared<ButtonWidget>(speak_label);
    speak_btn->setPadding(8.0f);
    auto finish_ptr = std::make_shared<std::function<void()>>();
    *finish_ptr = [input, status, speak_label, send] {
        speak_label->setText("Speak");
        status->setText("Turning speech into text…");
        voice.stopAndTranscribe([input, status, send](std::string text, std::string error) {
            XApplication::post([input, status, send, text = std::move(text), error = std::move(error)] {
                if (!error.empty()) { status->setText(error); return; }
                status->setText("");
                input->setText(text);
                send();
            });
        });
    };
    speak_btn->setOnPressed([status, speak_label, finish_ptr] {
        if (voice.recording()) { (*finish_ptr)(); return; }
        if (convo.busy()) return;
        if (!voice.available()) { status->setText(voice.unavailableReason()); return; }
        // The desktop's microphone switch wins: don't listen while it's off.
        if (!g_xbus) return;
        g_xbus->Call("com.freebsdx.MicMute", static_cast<uint32_t>(MicMuteOpcode::GetState), {},
            [status, speak_label, finish_ptr](const XBusMessage& r) {
                MicMuteState st{};
                std::memcpy(&st, r.payload_, sizeof(st));
                const bool muted = st.muted_ != 0;
                XApplication::post([muted, status, speak_label, finish_ptr] {
                    if (muted) { status->setText("The microphone is muted (Quick Settings)."); return; }
                    // When they stop talking (or at the limit) it stops by itself:
                    // carry on as if Done was pressed.
                    const auto stopped = [speak_label, finish_ptr] {
                        XApplication::post([speak_label, finish_ptr] {
                            if (speak_label->text() == "Done") (*finish_ptr)();
                        });
                    };
                    if (!voice.start(stopped)) { status->setText("Couldn't start listening."); return; }
                    speak_label->setText("Done");
                    status->setText("Listening… it stops when you pause (or press Done).");
                });
            });
    });
#endif

    auto input_row = std::make_shared<FlexRow>();
    input_row->setGap(8.0f);
    input_row->setPadding(12.0f);
    input_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    input_row->addChild(input);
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
    url_input->setFlexGrow(1.0f);
    auto model_input = std::make_shared<TextInputWidget>("");
    model_input->setFlexGrow(1.0f);
    auto key_input = std::make_shared<TextInputWidget>("");
    key_input->setPasswordMode(true);
    key_input->setFlexGrow(1.0f);
    std::vector<std::string> claude_labels;
    for (const ClaudeModel& m : claudeModels()) claude_labels.emplace_back(m.label);
    auto claude_pick = std::make_shared<DropdownWidget>(std::move(claude_labels), 0);
    claude_pick->setFlexGrow(1.0f);

    // Fill the fields with what's kept for `id`.
    auto load_fields = [url_input, model_input, key_input, claude_pick](const std::string& id) {
        const Preset& p = presetFor(id);
        const ServerSettings e = settings.get(id);
        url_input->setText(e.url.empty() ? p.base_url : e.url);
        url_input->setPlaceholder(p.base_url[0] ? p.base_url : "https://… or http://localhost:port/v1");
        model_input->setText(e.model);
        model_input->setPlaceholder(p.model_hint);
        key_input->setText(e.key);
        key_input->setPlaceholder(p.key_hint);
        int sel = 0;
        for (size_t i = 0; i < claudeModels().size(); ++i)
            if (e.model == claudeModels()[i].id) sel = static_cast<int>(i);
        claude_pick->setSelected(sel);
    };

    std::vector<std::string> server_labels;
    int server_index = 0;
    for (size_t i = 0; i < presets().size(); ++i) {
        server_labels.emplace_back(presets()[i].label);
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

    auto save_settings = [editing, url_input, model_input, key_input, claude_pick, status, settings_shown, rebuild,
                          apply_settings] {
        if (convo.busy()) { status->setText("Wait for the answer (or press Stop) before changing the server."); return; }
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
        const bool saved = saveSettings(settings);
        if (apply_settings(true)) {
            *settings_shown = false;
            (*rebuild)();
        }
        if (!saved) status->setText("Settings work for now, but couldn't be saved.");
    };

    auto label = [kDim](const char* text) {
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
        "The first time the Assistant connects to a server, the desktop asks you to allow it.", 11.0f);
    note->setColor(kDim);
    auto save_btn = std::make_shared<ButtonWidget>("Save", save_settings);
    save_btn->setPadding(6.0f);
    save_btn->setBackgroundColor(kAccent);
    save_btn->setColor(kWhite);
    auto cancel_btn = std::make_shared<ButtonWidget>("Cancel", [settings_shown, rebuild] {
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

    auto build_panel = [settings_panel, editing, server_pick, url_input, model_input, key_input, claude_pick,
                        buttons, label, row] {
        settings_panel->clearChildren();
        settings_panel->addChild(row(label("Server"), server_pick));
        settings_panel->addChild(row(label("Address"), url_input));
        settings_panel->addChild(row(label("Model"), *editing == "anthropic" ? std::static_pointer_cast<Widget>(claude_pick)
                                                                               : std::static_pointer_cast<Widget>(model_input)));
        settings_panel->addChild(row(label("Key"), key_input));
        settings_panel->addChild(buttons);
    };

    // ── Header ────────────────────────────────────────────────────────────────
    auto title = std::make_shared<TextWidget>("Assistant", 16.0f);
    title->setFontWeight(600);
    title->setColor(kWhite);
    auto spacer = std::make_shared<Spacer>(1, 1);
    spacer->setFlexGrow(1.0f);
    auto new_btn = std::make_shared<ButtonWidget>("New chat", [clear_transcript, status] {
        if (convo.busy()) return;
        convo.clear();
        clear_transcript();
        status->setText("");
    });
    new_btn->setPadding(6.0f);
    auto settings_btn = std::make_shared<ButtonWidget>("Settings", [settings_shown, rebuild, editing, server_pick,
                                                                    load_fields] {
        *settings_shown = !*settings_shown;
        if (*settings_shown) {   // start from what's in use
            *editing = settings.server;
            for (size_t i = 0; i < presets().size(); ++i)
                if (settings.server == presets()[i].id) server_pick->setSelected(static_cast<int>(i));
            load_fields(*editing);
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
    header->addChild(new_btn);
    header->addChild(settings_btn);

    // A row, not a ContainerWidget: a container's padding didn't move its text off
    // the window's edge (layout-audit).
    auto status_row = std::make_shared<FlexRow>();
    status_row->setPadding(12.0f);
    status_row->addChild(status);

    auto root_col = std::make_shared<FlexColumn>();
    root_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);   // the header's band spans the window
    *rebuild = [root_col, header, settings_panel, settings_shown, build_panel, transcript_scroll, status_row, input_row] {
        root_col->clearChildren();
        root_col->addChild(header);
        if (*settings_shown) {
            build_panel();
            root_col->addChild(settings_panel);
        }
        root_col->addChild(transcript_scroll);
        root_col->addChild(status_row);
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
    return XApplication::Run(root, sock && *sock ? sock : "/tmp/freebsdx.sock", /*sandboxed=*/false,
                             /*is_shell=*/false,
        [](XBusClient& xbus) {
            g_xbus = &xbus;
            setToolBus(&xbus);
            XApplication::setTitle("Assistant");
        });
}
