#pragma once
// Settings, over the chat: the Assistant's name, whether it reads aloud, and the AI server it
// talks to. What's chosen here is a draft, and the panel says it (xkit/component.h); Save gives
// it to the app, Cancel leaves everything as it is.

#include "servers.h"

#include <xkit/component.h>
#include <xkit/theme.h>

#include <functional>
#include <memory>
#include <string>

namespace assistant {

class SettingsPanel : public fbx::xkit::Component {
public:
    struct Colours { fbx::xkit::Color panel, accent, dim, on_accent; };
    // `in_use`: the settings as they are, which outlive it.
    SettingsPanel(const Settings& in_use, Colours colours, std::function<void(const SettingsDraft&)> save, std::function<void()> cancel);

    void open();      // starting from what's in use

private:
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> build() override;
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> row(const std::string& name, std::shared_ptr<fbx::xkit::Widget> what) const;
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> model();
    [[nodiscard]] std::shared_ptr<fbx::xkit::Widget> buttons();
    // A field for one of the draft's texts.
    [[nodiscard]] std::shared_ptr<fbx::xkit::TextInputWidget> field(std::string& text, const std::string& hint);
    // The same for one of the server's: another server's are other fields.
    [[nodiscard]] std::shared_ptr<fbx::xkit::TextInputWidget> serverField(std::string& text, const std::string& hint);

    const Settings& in_use_;
    Colours colours_;
    std::function<void(const SettingsDraft&)> save_;
    std::function<void()> cancel_;
    SettingsDraft draft_;
};

}  // namespace assistant
