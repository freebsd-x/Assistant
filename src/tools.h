#pragma once

#include <ctime>
// What the AI may do on this computer, through the desktop's services: check the
// time and weather; search and add notes; read and add calendar events; open an
// app; read and set the volume; read the settings, and ask Settings to change dark
// mode, brightness, Bluetooth or Wi-Fi (Settings asks the person); start a timer
// or set an alarm, and list them (Clock asks); read a text file the person
// chooses in the desktop's file chooser (choosing it is their yes); read the text
// they copied (asked first); read the notifications (asked first for a model elsewhere)
// and clear some when the person asks. What changes something here is asked first (setAsk).

#include "json.h"

#include <functional>
#include <string>
#include <string_view>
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
    std::string png;    // a picture that goes with the text (look_at_window): never saved (withoutPictures)
    // Not an error, but not done either, and why: the model reads it in the text, and the
    // built-in commands' answer (quickAnswer) must not say it was done.
    enum class NotDone { No, Unanswered, Stopped, CantHere, DidntChange } not_done = NotDone::No;
};

// Set once the app is connected (from XApplication::Run's on_init).
void setToolBus(fbx::xkit::XBusClient* xbus);

// Asked before a tool changes something ("set the volume to 30%"): true = go
// ahead. Called on the worker thread, it waits for the person's answer. Unset: no.
void setAsk(std::function<bool(const std::string& what)> ask);

// What the person said this turn, in their own words (not a file's or a tool's): what
// clears notifications needs them to have asked for it, so a notification can't.
void setUserWords(const std::string& words);

// Whether Stop was pressed: a tool that waits (for an answer in Settings) gives up.
void setStopped(std::function<bool()> stopped);

// Whom a file's text goes to (the chooser says "Choose a file for Claude"), and
// whether that model runs on this computer: it gets less of a long file.
void setReader(const std::string& name, bool on_this_computer);

// Whether the model can be sent pictures (a window, look_at_window), and whose computers
// a picture goes to, as the person is asked: "Anthropic", "OpenAI", "Google".
void setPictures(bool sees, const std::string& provider);
std::string base64(std::string_view bytes);

// A file's text as the AI is sent it, from a file the person chose (an open
// descriptor: the app is sandboxed): "Text of the file ~/Documents/a.txt (all of it,
// 2 KB).", a line saying it's only what the file says, then its words between
// "<<<" and ">>>". Its first kFileCap bytes (kFileCapHere for a model on this
// computer); a file that isn't text is an error.
inline constexpr std::string_view kFileTextHead = "Text of the file ";
inline constexpr size_t kFileCap = 32 * 1024, kFileCapHere = 8 * 1024;
struct FileText {
    std::string shown;    // "~/Documents/a.txt"
    std::string size;     // "2 KB", "the first 32 KB of 300 KB"
    std::string block;    // what the AI is sent
    std::string error;    // why it can't be sent ("" if it can)
};
FileText fileText(int fd, const std::string& path, bool on_this_computer);
std::string shownPath(const std::string& path);   // "~/…" in the home folder
// What the person copied, as the AI is sent it, the same way: "Text you copied (all of
// it, 40 bytes).", the line saying it's only what was copied, then its words. Nothing
// copied (or a picture), or what isn't text, is an error.
inline constexpr std::string_view kCopiedTextHead = "Text you copied ";
FileText copiedText(const std::string& text, bool on_this_computer);
// `text` with a file's (or the copied) words taken out, its first line kept (what
// chats.json keeps).
std::string withoutText(const std::string& text);

// An answer from Settings or Clock to what was asked of them ("ask:answer=7:yes",
// "ask:list=9:…"), from the app's open requests. Anything else is ignored.
void answerFromApp(const std::string& what);

// Runs one tool; call it on a worker thread (it waits for the desktop's answer).
// Why the Assistant shouldn't add an event on `date` (YYYY-MM-DD) as of `now`, or
// "" if it may: a date that isn't one, one in the past, or one more than two
// years away (a small model makes one up when none was given).
std::string dateProblem(const std::string& date, std::time_t now);

// `their_words`: the person asked for exactly this (a built-in command), not a model: canceling
// or skipping a reminder isn't asked about again.
ToolOutput runTool(const std::string& name, const Json& input, bool their_words = false);
// "checking the weather", for the status line.
std::string toolActivity(const std::string& name);

}  // namespace assistant
