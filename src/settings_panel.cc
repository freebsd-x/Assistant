#include "settings_panel.h"

#include <xkit/translator.h>
#include <xkit/widget.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace assistant {

using namespace fbx::xkit;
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
    setState([this] { draft_ = draftOf(in_use_); });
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

    auto all = std::make_shared<FlexColumn>(std::vector<W>{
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
        })),
        row(tr("Address"), serverField(draft_.at.url, p.base_url[0] ? std::string(p.base_url) : tr("https://… or http://localhost:port/v1"))),
        row(tr("Model"), model()),
        row(tr("Key"), key),
        buttons(),
    });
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
    f->setOnChanged([&text](const std::string& now) { text = now; });   // (one of draft_'s; the field shows it already)
    return f;
}

std::shared_ptr<TextInputWidget> SettingsPanel::serverField(std::string& text, const std::string& hint) {
    auto f = field(text, hint);
    f->setKey(draft_.server);
    return f;
}

}  // namespace assistant
