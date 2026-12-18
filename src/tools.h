#pragma once
// What the AI may do on this computer: check the time and weather, search and
// add notes, add calendar events, through the desktop's services.

#include "json.h"

#include <string>
#include <vector>

namespace fbx::xkit { class XBusClient; }

namespace assistant {

struct ToolSpec {
    std::string name;
    std::string description;
    Json        schema;   // JSON Schema of the input: an object, every property required
};
const std::vector<ToolSpec>& toolSpecs();

struct ToolOutput {
    std::string text;
    bool        error = false;
};

// Set once the app is connected (from XApplication::Run's on_init).
void setToolBus(fbx::xkit::XBusClient* xbus);

// Runs one tool; call it on a worker thread (it waits for the desktop's answer).
ToolOutput runTool(const std::string& name, const Json& input);
// "checking the weather", for the status line.
std::string toolActivity(const std::string& name);

}  // namespace assistant
