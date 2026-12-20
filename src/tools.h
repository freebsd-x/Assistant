#pragma once

#include <ctime>
// What the AI may do on this computer, through the desktop's services: check the
// time and weather; search and add notes; read and add calendar events; open an
// app; read and set the volume; read the settings, and ask Settings to change dark
// mode, brightness, Bluetooth or Wi-Fi (Settings asks the person); start a timer
// or set an alarm, and list them (Clock asks). What changes something here is
// asked first (setAsk).

#include "json.h"

#include <functional>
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

// Asked before a tool changes something ("set the volume to 30%"): true = go
// ahead. Called on the worker thread, it waits for the person's answer. Unset: no.
void setAsk(std::function<bool(const std::string& what)> ask);

// Whether Stop was pressed: a tool that waits (for an answer in Settings) gives up.
void setStopped(std::function<bool()> stopped);

// An answer from Settings or Clock to what was asked of them ("ask:answer=7:yes",
// "ask:list=9:…"), from the app's open requests. Anything else is ignored.
void answerFromApp(const std::string& what);

// Runs one tool; call it on a worker thread (it waits for the desktop's answer).
// Why the Assistant shouldn't add an event on `date` (YYYY-MM-DD) as of `now`, or
// "" if it may: a date that isn't one, one in the past, or one more than two
// years away (a small model makes one up when none was given).
std::string dateProblem(const std::string& date, std::time_t now);

ToolOutput runTool(const std::string& name, const Json& input);
// "checking the weather", for the status line.
std::string toolActivity(const std::string& name);

}  // namespace assistant
