#include "settings_panel.h"

#include <xkit/translator.h>
#include <xkit/widget.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

namespace assistant {

using namespace fbx::xkit;
using namespace fbx::shared;
using W = std::shared_ptr<Widget>;

namespace {

// A menu of `labels`, `now` chosen.
W menu(std::vector<std::string> labels, int now, std::function<void(size_t)> choose) {
    const size_t count = labels.size();
    auto m = std::make_shared<DropdownWidget>(std::move(labels), now, [count, choose = std::move(choose)](int i) {
        if (i >= 0 && static_cast<size_t>(i) < count) choose(static_cast<size_t>(i));
    });
    m->setFlexGrow(1.0f);
    return m;
}

const std::vector<std::string> kSpeak{"off", "voice", "always"};

}  // namespace

SettingsPanel::SettingsPanel(const Settings& in_use, Colours colours, std::function<void(const SettingsDraft&)> save, std::function<void()> cancel)
    : in_use_(in_use), colours_(colours), save_(std::move(save)), cancel_(std::move(cancel)), draft_(draftOf(in_use)) {}

void SettingsPanel::open() {
    setState([this] { draft_ = draftOf(in_use_); removing_ = false; });
    if (draft_.server == "llamacpp") askLocal(LocalAiOpcode::GetState);
}

// Asked, and again each second while something's going on.
void SettingsPanel::askLocal(LocalAiOpcode what) {
    if (!ask_local_) return;
    if (what == LocalAiOpcode::SetUp) setState([this] { asking_ = true; });
    ask_local_(what, what == LocalAiOpcode::SetUp ? speech_too_ : false, [this, what, alive = std::weak_ptr(alive_)](const LocalAiState& s) {
        if (alive.expired()) return;
        setState([&] {
            local_ = s;
            if (what == LocalAiOpcode::SetUp) asking_ = false;
        });
        const auto is = static_cast<LocalAiIs>(s.is_);
        // (Just agreed to, it may not have begun yet: looked at again too.)
        const bool goes_on = is == LocalAiIs::Fetching || is == LocalAiIs::Checking || is == LocalAiIs::Starting ||
                             ((what == LocalAiOpcode::SetUp || what == LocalAiOpcode::Start) && !s.declined_);
        if (!goes_on || waiting_) return;
        waiting_ = true;
        std::thread([this, alive] {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            XApplication::post([this, alive] {
                if (alive.expired()) return;
                waiting_ = false;
                askLocal(LocalAiOpcode::GetState);
            });
        }).detach();
    });
}

W SettingsPanel::local() {
    const auto size = [](uint64_t bytes) {
        char t[32];
        std::snprintf(t, sizeof(t), bytes >= 1'000'000'000 ? "%.1f GB" : "%.0f MB", static_cast<double>(bytes) / (bytes >= 1'000'000'000 ? 1e9 : 1e6));
        return std::string(t);
    };
    std::vector<W> in;
    const auto says = [&](const std::string& text) {
        auto t = std::make_shared<TextWidget>(text, textSize(TextRole::Body));
        t->setColor(colours_.dim);
        t->setWrap(true);
        t->setFlexGrow(1.0f);
        in.push_back(t);
    };
    const auto button = [&](const char* name, std::function<void()> does) {
        auto b = std::make_shared<ButtonWidget>(tr(name), std::move(does));
        b->setPadding(6.0f);
        in.push_back(b);
    };
    const auto set_up = [&](const char* name) { button(name, [this] { askLocal(LocalAiOpcode::SetUp); }); };
    const auto speech = [&] {
        if (local_->speech_) return;
        in.push_back(std::make_shared<CheckboxWidget>(speech_too_, [this](bool on) { setState([&] { speech_too_ = on; }); }));
        auto t = std::make_shared<TextWidget>(trf("For voice too ({0})", {size(local_->speech_bytes_)}), 12.0f);
        t->setColor(colours_.dim);
        in.push_back(t);
    };
    if (!local_) {
        says(tr("Looking for it…"));
    } else if (asking_) {
        says(tr("The desktop is asking you whether to set it up."));
    } else if (removing_) {
        says(tr("Delete the model? It would have to be downloaded again."));
        button("Cancel", [this] { setState([this] { removing_ = false; }); });
        button("Delete", [this] { setState([this] { removing_ = false; }); askLocal(LocalAiOpcode::Remove); });
    } else {
        switch (static_cast<LocalAiIs>(local_->is_)) {
        case LocalAiIs::Absent:
            if (!local_->program_) {   // (said before 1 GB is fetched that nothing could run)
                says(tr("The program that runs it isn't on this computer. Install the package llama-cpp first."));
                button("Look Again", [this] { askLocal(LocalAiOpcode::GetState); });
                break;
            }
            says(trf("It isn't on this computer yet. The model is {0}.", {size(local_->model_bytes_)}));
            speech();
            set_up("Set Up…");
            break;
        case LocalAiIs::Fetching:
            says(trf("Downloading: {0} of {1}", {size(local_->done_), size(local_->all_)}));
            button("Stop", [this] { askLocal(LocalAiOpcode::Stop); });
            break;
        case LocalAiIs::Checking: says(tr("Checking what was downloaded…")); break;
        case LocalAiIs::Starting: says(tr("Starting…")); break;
        case LocalAiIs::Ready:
            says(tr("Ready. It starts when you sign in."));
            button("Remove…", [this] { setState([this] { removing_ = true; }); });
            break;
        case LocalAiIs::Stopped:
            says(local_->program_ ? tr("It's here, but it isn't running.") : tr("The model is here, but the program that runs it isn't: the package llama-cpp."));
            if (local_->program_) button("Start", [this] { askLocal(LocalAiOpcode::Start); });
            button("Remove…", [this] { setState([this] { removing_ = true; }); });
            break;
        case LocalAiIs::Failed: {
            const std::string why(local_->why_, ::strnlen(local_->why_, sizeof(local_->why_)));
            says(tr(why));
            set_up("Try Again…");
            break;
        }
        }
    }
    auto r = std::make_shared<FlexRow>(std::move(in));
    r->setGap(8.0f);
    r->setFlexGrow(1.0f);
    r->setCrossAxisAlignment(CrossAxisAlignment::Center);
    return r;
}

W SettingsPanel::build() {
    std::vector<std::string> servers;
    int server = 0;
    for (const Preset& p : presets()) {
        if (draft_.server == p.id) server = static_cast<int>(servers.size());
        servers.push_back(tr(p.label));
    }
    const int speak = static_cast<int>(std::find(kSpeak.begin(), kSpeak.end(), draft_.speak) - kSpeak.begin());
    const Preset& p = presetFor(draft_.server);

    auto key = serverField(draft_.at.key, tr(p.key_hint));
    key->setPasswordMode(true);

    std::vector<W> rows{
        row(tr("Name"), field(draft_.name, tr("Assistant (or the server's own name)"))),
        row(tr("Read aloud"), menu({tr("Off"), tr("When I ask by voice"), tr("Always")}, speak,
                                   [this](size_t i) { setState([&] { draft_.speak = kSpeak[i]; }); })),
        // After a spoken answer to a spoken question: listen for more (hands-free), or not.
        row(tr("Follow-ups"), menu({tr("Listen for more after answering aloud"), tr("Off")}, draft_.follow_up ? 0 : 1,
                                   [this](size_t i) { setState([&] { draft_.follow_up = i == 0; }); })),
        row(tr("Server"), menu(std::move(servers), server, [this](size_t i) {
            setState([&] {
                draft_.server = presets()[i].id;
                draft_.at = shownFor(in_use_, draft_.server);
            });
            if (draft_.server == "llamacpp") askLocal(LocalAiOpcode::GetState);
        })),
    };
    if (draft_.server == "llamacpp" && ask_local_) rows.push_back(row("", local()));
    rows.insert(rows.end(), {
        row(tr("Address"), serverField(draft_.at.url, p.base_url[0] ? std::string(p.base_url) : tr("https://… or http://localhost:port/v1"))),
        row(tr("Model"), model()),
        row(tr("Key"), key),
        buttons(),
    });
    auto all = std::make_shared<FlexColumn>(std::move(rows));
    all->setGap(8.0f);
    all->setPadding(12.0f);
    all->setBackgroundColor(colours_.panel);
    return all;
}

// Claude's are a list; another server's is typed.
W SettingsPanel::model() {
    if (draft_.server != "anthropic") return serverField(draft_.at.model, tr(presetFor(draft_.server).model_hint));
    std::vector<std::string> labels;
    int now = 0;
    for (const ClaudeModel& m : claudeModels()) {
        if (draft_.at.model == m.id) now = static_cast<int>(labels.size());
        labels.push_back(tr(m.label));
    }
    return menu(std::move(labels), now, [this](size_t i) { setState([&] { draft_.at.model = claudeModels()[i].id; }); });
}

W SettingsPanel::buttons() {
    auto note = std::make_shared<TextWidget>(tr("The first time the Assistant connects to a server, the desktop asks you to allow it."), 11.0f);
    note->setColor(colours_.dim);
    auto grow = std::make_shared<Spacer>(1, 1);
    grow->setFlexGrow(1.0f);
    auto cancel = std::make_shared<ButtonWidget>(tr("Cancel"), [this] { cancel_(); });
    cancel->setPadding(6.0f);
    auto save = std::make_shared<ButtonWidget>(tr("Save"), [this] { save_(draft_); });
    save->setPadding(6.0f);
    save->setBackgroundColor(colours_.accent);
    save->setColor(colours_.on_accent);
    auto r = std::make_shared<FlexRow>(std::vector<W>{note, grow, cancel, save});
    r->setGap(8.0f);
    return r;
}

W SettingsPanel::row(const std::string& name, W what) const {
    auto label = std::make_shared<TextWidget>(name, 12.0f);
    label->setColor(colours_.dim);
    auto r = std::make_shared<FlexRow>(std::vector<W>{std::make_shared<ContainerWidget>(70.0f, 24.0f, label), std::move(what)});   // (the fields line up)
    r->setGap(8.0f);
    r->setCrossAxisAlignment(CrossAxisAlignment::Center);
    return r;
}

std::shared_ptr<TextInputWidget> SettingsPanel::field(std::string& text, const std::string& hint) {
    auto f = std::make_shared<TextInputWidget>(text);
    f->setPadding(8.0f);
    f->setBorderRadius(radius::control);
    f->setFixedSize(0, 34.0f);                       // (as wide as the row gives it)
    f->setBackgroundColor(ThemeRole::Background);    // (on the panel: the window's colour, or it can't be seen)
    f->setFlexGrow(1.0f);
    f->setPlaceholder(hint);
    f->setOnSubmit([this](const std::string&) { save_(draft_); });      // (Enter is Save)
    f->setOnChanged([&text](const std::string& now) { text = now; });   // (one of draft_'s; the field shows it already)
    return f;
}

std::shared_ptr<TextInputWidget> SettingsPanel::serverField(std::string& text, const std::string& hint) {
    auto f = field(text, hint);
    f->setKey(draft_.server);
    return f;
}

}  // namespace assistant
