#pragma once
// Settings, over the chat: the Assistant's name, whether it reads aloud, and the AI server it
// talks to. What's chosen here is a draft, and the panel says it (xkit/component.h); Save gives
// it to the app, Cancel leaves everything as it is.

#include "servers.h"

#include <xkit/component.h>
#include <shared/protocol.h>
#include <xkit/theme.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace assistant {

class SettingsPanel : public fbx::xkit::Component {
public:
    struct Colours { fbx::xkit::Color panel, accent, dim, on_accent; };
    // `in_use`: the settings as they are, which outlive it.
    SettingsPanel(const Settings& in_use, Colours colours, std::function<void(const SettingsDraft&)> save, std::function<void()> cancel);

    void open();      // starting from what's in use

    // The AI on this computer (com.freebsdx.LocalAi), asked by the app: `then` on the UI thread.
    using Local = std::function<void(fbx::shared::LocalAiOpcode, bool speech, std::function<void(const fbx::shared::LocalAiState&)> then)>;
    void setLocal(Local ask) { ask_local_ = std::move(ask); }

private:
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> build() override;
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> row(const std::string& name, std::shared_ptr<fbx::xkit::Widget> what) const;
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> model();
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> buttons();
    // How the AI on this computer is, and what can be done about it.
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> local();
    void askLocal(fbx::shared::LocalAiOpcode what);
    // A field for one of the draft's texts.
    [[nodiscard]] std::shared_ptr<fbx::xkit::TextInputWidget> field(std::string& text, const std::string& hint);
    // The same for one of the server's: another server's are other fields.
    [[nodiscard]] std::shared_ptr<fbx::xkit::TextInputWidget> serverField(std::string& text, const std::string& hint);

    const Settings& in_use_;
    Colours colours_;
    std::function<void(const SettingsDraft&)> save_;
    std::function<void()> cancel_;
    SettingsDraft draft_;
    Local ask_local_;
    std::optional<fbx::shared::LocalAiState> local_;   // as last heard
    bool waiting_ = false;                             // to ask again
    bool asking_ = false;                              // set up: the desktop's question is up
    bool removing_ = false;                            // Remove was pressed: once more to do it
    bool speech_too_ = true;                           // the speech model as well
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace assistant
