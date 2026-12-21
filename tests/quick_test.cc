// Built-in commands: what is recognised, as what, and what is left to the model.
#include "../src/quick.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace assistant;

static int failures = 0;
#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

static std::string what(const std::string& question) {
    const auto q = quickCommand(question);
    if (!q) return "-";
    std::string s = q->tool;
    if (q->volume_by) s += " by " + std::to_string(q->volume_by);
    if (q->args.size()) s += " " + q->args.dump();
    return s;
}

#define IS(question, expected)                                                    \
    do {                                                                          \
        const std::string got = what(question);                                   \
        if (got != (expected)) {                                                  \
            std::fprintf(stderr, "%s:%d: %s\n   got: %s\n  want: %s\n", __FILE__, __LINE__, question, got.c_str(), expected); \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

static void timers() {
    IS("Set a timer for 10 minutes", R"(set_timer {"minutes":10,"label":""})");
    IS("10 minute timer", R"(set_timer {"minutes":10,"label":""})");
    IS("set a 5-minute timer please", R"(set_timer {"minutes":5,"label":""})");
    IS("timer for 90 seconds", R"(set_timer {"minutes":1.5,"label":""})");
    IS("Timer 1 hour 30 minutes", R"(set_timer {"minutes":90,"label":""})");
    IS("set a timer for half an hour", R"(set_timer {"minutes":30,"label":""})");
    IS("10분 타이머 맞춰줘", R"(set_timer {"minutes":10,"label":""})");
    IS("30초 타이머", R"(set_timer {"minutes":0.5,"label":""})");
    IS("라면 3분 타이머 맞춰줘", R"(set_timer {"minutes":3,"label":"라면"})");
    IS("1시간 반 타이머 설정해 주세요", R"(set_timer {"minutes":90,"label":""})");
    IS("타이머 5분", R"(set_timer {"minutes":5,"label":""})");
    IS("3분짜리 타이머를 맞춰줘", R"(set_timer {"minutes":3,"label":""})");
    // Left to the model
    IS("set a timer", "-");
    IS("How do I set a timer in Python?", "-");
    IS("Remind me in an hour and a half to check the oven", "-");
    IS("타이머 어떻게 써?", "-");
}

static void alarms() {
    IS("Wake me up at 7:30 tomorrow", R"(set_alarm {"time":"07:30","repeat":"once","label":""})");
    IS("Set an alarm for 6pm", R"(set_alarm {"time":"18:00","repeat":"once","label":""})");
    IS("alarm at 6:45 am on weekdays", R"(set_alarm {"time":"06:45","repeat":"weekdays","label":""})");
    IS("set an alarm for 12 am", R"(set_alarm {"time":"00:00","repeat":"once","label":""})");
    IS("평일 아침 6시 50분에 알람 맞춰줘", R"(set_alarm {"time":"06:50","repeat":"weekdays","label":""})");
    IS("내일 7시 반에 깨워줘", R"(set_alarm {"time":"07:30","repeat":"once","label":""})");
    IS("오후 3시 알람", R"(set_alarm {"time":"15:00","repeat":"once","label":""})");
    IS("알람 저녁 9시", R"(set_alarm {"time":"21:00","repeat":"once","label":""})");
    IS("매일 오전 8시에 알람 설정해줘", R"(set_alarm {"time":"08:00","repeat":"every day","label":""})");
    // Left to the model
    IS("what alarms do I have?", "-");
    IS("set an alarm for 25:00", "-");
    IS("알람 꺼줘", "-");
}

static void sound() {
    IS("Turn the volume to 30", R"(set_volume {"level":30})");
    IS("volume 50%", R"(set_volume {"level":50})");
    IS("turn the volume down a bit", "set_volume by -10");
    IS("louder", "set_volume by 10");
    IS("Mute the sound", R"(set_mute {"muted":true})");
    IS("unmute", R"(set_mute {"muted":false})");
    IS("볼륨 좀 줄여줘", "set_volume by -10");
    IS("소리 키워줘", "set_volume by 10");
    IS("볼륨 30으로 해줘", R"(set_volume {"level":30})");
    IS("소리 다시 켜줘", R"(set_mute {"muted":false})");
    IS("음소거 해제해줘", R"(set_mute {"muted":false})");
    IS("음소거", R"(set_mute {"muted":true})");
    IS("소리 꺼줘", R"(set_mute {"muted":true})");
    // Left to the model
    IS("How loud is it?", "-");
    IS("volume 300", "-");
    IS("why is there no sound?", "-");
}

static void settings() {
    IS("Turn on dark mode", R"(change_setting {"setting":"dark_mode","value":"on"})");
    IS("dark mode off", R"(change_setting {"setting":"dark_mode","value":"off"})");
    IS("switch to light mode", R"(change_setting {"setting":"dark_mode","value":"off"})");
    IS("Turn off Bluetooth", R"(change_setting {"setting":"bluetooth","value":"off"})");
    IS("set brightness to 70%", R"(change_setting {"setting":"brightness","value":"70"})");
    IS("화면 밝기 50으로 해줘", R"(change_setting {"setting":"brightness","value":"50"})");
    IS("다크 모드 켜줘", R"(change_setting {"setting":"dark_mode","value":"on"})");
    IS("다크모드로 바꿔줘", R"(change_setting {"setting":"dark_mode","value":"on"})");
    IS("블루투스 꺼줘", R"(change_setting {"setting":"bluetooth","value":"off"})");
    // Left to the model
    IS("Is Bluetooth on?", "-");
    IS("what is dark mode?", "-");
    IS("brightness 150", "-");
}

static void weather() {
    IS("What's the weather like?", "get_weather");
    IS("weather today", "get_weather");
    IS("Do I need an umbrella today?", "get_weather");
    IS("오늘 날씨 어때?", "get_weather");
    IS("날씨 알려줘", "get_weather");
    IS("What's the weather like in Paris?", "-");
    IS("내일 날씨 어때?", "-");   // (get_weather is today's)
    IS("Hi!", "-");
    IS("고마워", "-");
}

static void answers() {
    QuickCommand t = *quickCommand("라면 3분 타이머");
    CHECK(quickAnswer("라면 3분 타이머", t, {"Timer started: 3 min."}) == "라면 3분 타이머를 시작했어요.");
    QuickCommand t2 = *quickCommand("timer for 90 seconds");
    CHECK(quickAnswer("timer for 90 seconds", t2, {"ok"}) == "Timer started: 1 minute 30 seconds.");
    QuickCommand a = *quickCommand("평일 아침 6시 50분에 알람 맞춰줘");
    CHECK(quickAnswer("평일 아침 6시 50분에 알람 맞춰줘", a, {"ok"}) == "평일 오전 6:50 알람을 맞췄어요.");
    QuickCommand a2 = *quickCommand("Set an alarm for 6pm");
    CHECK(quickAnswer("Set an alarm for 6pm", a2, {"ok"}) == "Alarm set for 6:00 PM.");
    QuickCommand v = *quickCommand("볼륨 좀 줄여줘");
    CHECK(quickAnswer("볼륨 좀 줄여줘", v, {"Done. The volume is 30%."}) == "볼륨을 30%로 맞췄어요.");
    // Said no, or it failed: said so.
    CHECK(quickAnswer("Turn off Bluetooth", *quickCommand("Turn off Bluetooth"),
                      {"The person said no, so nothing was changed. Don't try it another way."}) == "OK, nothing was changed.");
    CHECK(quickAnswer("블루투스 꺼줘", *quickCommand("블루투스 꺼줘"), {"Settings didn't answer.", true}) == "Settings didn't answer.");
}

// Listening for more after an answer: what ends the conversation.
static void endings() {
    for (const char* said : {"That's all.", "Thanks!", "thank you", "Thank you very much.", "No, thanks.", "no thank you",
                             "OK, that's it", "Okay.", "never mind", "Stop.", "I'm done", "bye", "Got it, thanks.",
                             "됐어", "됐어요.", "아니, 괜찮아요", "고마워", "고마워요!", "감사합니다.", "이제 그만", "그만해 줘",
                             "알겠어요", "응, 고마워", "없어요", "끝"})
        if (!endsConversation(said)) { std::fprintf(stderr, "%s:%d: not an end: %s\n", __FILE__, __LINE__, said); ++failures; }
    // More to ask, or an answer to its question: not the end.
    for (const char* said : {"No", "no.", "아니", "Yes", "네", "And tomorrow?", "thanks, and what about tomorrow",
                             "No, make it 15 minutes", "Stop the timer", "thank you, set another one", "내일은?",
                             "아니 15분으로 해줘", "고마워 그리고 알람도 맞춰줘", "Thanks for nothing, try again",
                             "", "Thanks a lot for the help with the long email I need to write to my manager"})
        if (endsConversation(said)) { std::fprintf(stderr, "%s:%d: taken as the end: %s\n", __FILE__, __LINE__, said); ++failures; }
}

int main() {
    endings();
    timers();
    alarms();
    sound();
    settings();
    weather();
    answers();
    if (failures) return 1;
    std::puts("quick: all passed");
    return 0;
}
