#pragma once
// Built-in commands: the everyday requests ("10분 타이머", "set an alarm for 7:30",
// "볼륨 30", "turn off Bluetooth", "오늘 날씨 어때?", "what's on tomorrow?", "금요일 3시에
// 치과 추가해 줘") recognised here, in Korean and
// English, without asking the model. A small model on this PC gets them wrong a
// third of the time (tests/eval); these are done at once, as asked.
//
// Only a whole question that is one such command is recognised; anything more
// ("set a timer in Python?", "remind me in an hour to call Sam") goes to the model.
#include "json.h"
#include "tools.h"

#include <ctime>
#include <optional>
#include <string>

namespace assistant {

struct QuickCommand {
    enum class Kind {
        Do,     // done here, and answered here
        Look,   // looked up here; the model answers with what was found
    };
    Kind        kind = Kind::Do;
    std::string tool;   // as the model would call it (toolSpecs())
    Json        args = Json::object();
    int         volume_by = 0;   // set_volume: up or down from where it is, instead of "level"
    std::string when_en, when_ko;   // the calendar's days, as said back: "tomorrow", "다음 주"
    // "메일 알림 지워 줘": 알림 is a reminder and a notification both. No reminder about it:
    // that app's notifications are cleared instead (asked first, as ever).
    bool        or_notices = false;
};

// `now` decides what "tomorrow" and "this Friday" are.
std::optional<QuickCommand> quickCommand(const std::string& question, std::time_t now = std::time(nullptr));

// Does it (asking the person where the tool does), as runTool.
ToolOutput runQuick(const QuickCommand& q);

// The answer to a Do, in the question's language: what was done, or why not.
std::string quickAnswer(const std::string& question, const QuickCommand& q, const ToolOutput& out);

// What a Look found, for the end of the question the model is sent.
std::string quickNote(const QuickCommand& q, const ToolOutput& out);

// Said when it listens for more after an answer: that's all ("thanks", "that's
// it", "됐어", "고마워요")? Then the conversation ends and nothing is asked. A
// bare "no" or "아니" isn't (it may answer the Assistant's question).
bool endsConversation(const std::string& said);

}  // namespace assistant
