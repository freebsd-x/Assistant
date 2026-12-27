#include "quick.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <regex>
#include <vector>

#include <shared/personal_data.h>
#include <xkit/translator.h>

namespace assistant {

namespace {

// (std::regex reads UTF-8 as bytes: a Korean word is matched as written, and a
// '?' never follows one directly, only a group.)
using std::regex;
namespace personal = fbx::shared::personal;
using std::smatch;

bool hasHangul(const std::string& s) {
    for (size_t i = 0; i + 2 < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c >= 0xEA && c <= 0xED) return true;   // U+A000..U+DFFF leads, syllables among them
    }
    return false;
}

// Lower case (ASCII), one space between words, no punctuation at the ends, no
// "please" or "can you".
std::string normal(const std::string& q) {
    std::string s;
    for (size_t i = 0; i < q.size(); ++i) {
        char c = q[i];
        if (q.compare(i, 3, "’") == 0) { s += '\''; i += 2; continue; }
        if (c == '-' || c == '\t' || c == '\n' || c == '\r') c = ' ';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c == ' ' && (s.empty() || s.back() == ' ')) continue;
        s += c;
    }
    const auto trimEnds = [&s] {
        while (!s.empty() && std::string(" .!?~,").find(s.back()) != std::string::npos) s.pop_back();
        while (!s.empty() && s.front() == ' ') s.erase(0, 1);
    };
    trimEnds();
    static const regex lead("^(?:hey |ok |okay |please |can you |could you |would you |will you )+");
    static const regex tail("(?: please| for me| now)+$");
    s = std::regex_replace(s, lead, "");
    s = std::regex_replace(s, tail, "");
    trimEnds();
    return s;
}

// A Korean request's ending: "맞춰줘", "설정해 주세요", "해줄래", "좀 해줘"…, and the
// object marker before it.
std::string koCore(const std::string& s) {
    static const regex tail(
        "(?: ?(?:좀 )?(?:맞춰|맞춰 ?놔|설정해|설정|해|해 ?놔|시작해|돌려|부탁해)(?: ?(?:줘|주세요|줄래|줄래요|요|봐))?)$");
    static const regex marker("(?:을|를)$");
    std::string c = std::regex_replace(s, tail, "");
    c = std::regex_replace(c, marker, "");
    while (!c.empty() && c.back() == ' ') c.pop_back();
    return c;
}

// "10 minutes", "an hour and a half", "1h 30m", "90 seconds"; "1시간 반", "3분", "30초".
std::optional<double> minutesIn(const std::string& d) {
    if (d == "half an hour" || d == "half hour" || d == "30분" || d == "반 시간") return 30;
    if (d == "an hour and a half" || d == "one and a half hours" || d == "1시간 반") return 90;
    if (d == "a minute" || d == "one minute") return 1;
    if (d == "an hour" || d == "one hour") return 60;
    static const regex en(
        "^(?:(\\d+(?:\\.\\d+)?) ?(?:hours?|hrs?|h))?(?: ?(?:and )?(\\d+(?:\\.\\d+)?) ?(?:minutes?|mins?|m))?"
        "(?: ?(?:and )?(\\d+) ?(?:seconds?|secs?|s))?$");
    static const regex ko("^(?:(\\d+) ?시간)?(?: ?(\\d+) ?분)?(?: ?(\\d+) ?초)?(?: ?(반))?$");
    smatch m;
    if (std::regex_match(d, m, en) && (m[1].matched || m[2].matched || m[3].matched)) {
        double v = 0;
        if (m[1].matched) v += std::stod(m[1].str()) * 60;
        if (m[2].matched) v += std::stod(m[2].str());
        if (m[3].matched) v += std::stod(m[3].str()) / 60;
        return v > 0 ? std::optional<double>(v) : std::nullopt;
    }
    if (std::regex_match(d, m, ko) && (m[1].matched || m[2].matched || m[3].matched)) {
        double v = 0;
        if (m[1].matched) v += std::stod(m[1].str()) * 60;
        if (m[2].matched) v += std::stod(m[2].str());
        if (m[3].matched) v += std::stod(m[3].str()) / 60;
        if (m[4].matched) v += m[3].matched ? 0 : m[2].matched ? 0.5 : 30;   // "1시간 반", "3분 반"
        return v > 0 ? std::optional<double>(v) : std::nullopt;
    }
    return std::nullopt;
}

std::optional<QuickCommand> timer(const std::string& s) {
    const auto make = [](double minutes, std::string label) -> std::optional<QuickCommand> {
        if (minutes <= 0 || minutes >= 100 * 60) return std::nullopt;
        QuickCommand q;
        q.tool = "set_timer";
        q.args.set("minutes", std::round(minutes * 600) / 600);   // (to the tenth of a second)
        q.args.set("label", std::move(label));
        return q;
    };
    smatch m;
    static const regex en1("^(?:set |start )?(?:a |an )?timer (?:for )?(.+?)(?: (?:called|for) (.+))?$");
    static const regex en2("^(?:set |start )?(?:a |an )?(.+?) timer(?: (?:called|for) (.+))?$");
    for (const regex* r : {&en1, &en2}) {
        if (std::regex_match(s, m, *r))
            if (auto v = minutesIn(m[1].str())) return make(*v, m[2].str());
    }
    // Korean: "[label] 3분 [짜리] 타이머", "타이머 3분"
    const std::string c = koCore(s);
    static const regex ko1("^(.+?)(?: ?짜리)? ?타이머$");
    static const regex ko2("^타이머 (.+)$");
    if (std::regex_match(c, m, ko2))
        if (auto v = minutesIn(m[1].str())) return make(*v, "");
    if (std::regex_match(c, m, ko1)) {
        // The longest end of it that is a length; what's before it, the label.
        const std::string all = m[1].str();
        for (size_t at = 0; at <= all.size(); at = all.find(' ', at) == std::string::npos ? all.size() + 1 : all.find(' ', at) + 1) {
            const std::string tail = all.substr(at);
            if (auto v = minutesIn(tail)) {
                std::string label = at ? all.substr(0, at - 1) : "";
                return make(*v, label);
            }
        }
    }
    return std::nullopt;
}

std::string hhmm(int h, int m) {
    char b[8];
    std::snprintf(b, sizeof(b), "%02d:%02d", h, m);
    return b;
}

std::optional<QuickCommand> sound(const std::string& s) {
    QuickCommand q;
    smatch m;
    const auto level = [&q](int n) -> std::optional<QuickCommand> {
        if (n < 0 || n > 100) return std::nullopt;
        q.tool = "set_volume";
        q.args.set("level", n);
        return q;
    };
    const auto by = [&q](int step) {
        q.tool = "set_volume";
        q.volume_by = step;
        return q;
    };
    const auto mute = [&q](bool on) {
        q.tool = "set_mute";
        q.args.set("muted", on);
        return q;
    };
    static const regex en_level("^(?:set |turn |change |put )?(?:the )?(?:volume|sound)(?: level)? (?:to |at )?(\\d{1,3}) ?(?:%|percent)?$");
    static const regex en_level2("^volume (\\d{1,3})$");
    static const regex en_by1("^(?:turn |put )?(?:the )?(?:volume|sound) (up|down)(?: a bit| a little)?$");
    static const regex en_by2("^turn (up|down) (?:the )?(?:volume|sound)(?: a bit| a little)?$");
    static const regex en_by3("^(?:make it |it's too )?(louder|quieter|too loud)$");
    static const regex en_mute("^(mute|unmute)(?: (?:the )?(?:sound|volume|audio|speakers?))?$");
    if (std::regex_match(s, m, en_level) || std::regex_match(s, m, en_level2)) return level(std::stoi(m[1].str()));
    if (std::regex_match(s, m, en_by1) || std::regex_match(s, m, en_by2)) return by(m[1].str() == "up" ? 10 : -10);
    if (std::regex_match(s, m, en_by3)) return by(m[1].str() == "louder" ? 10 : -10);
    if (std::regex_match(s, m, en_mute)) return mute(m[1].str() == "mute");
    if (s == "turn off the sound" || s == "turn the sound off") return mute(true);
    if (s == "turn on the sound" || s == "turn the sound on" || s == "turn the sound back on") return mute(false);
    // Korean
    static const regex ko_level("^(?:볼륨|소리|음량)(?:을|를)? (\\d{1,3}) ?(?:%|퍼센트)?(?:으로|로)?$");
    static const regex ko_by("^(?:볼륨|소리|음량)(?:을|를)? (?:좀 |조금 |약간 )?(줄여|낮춰|작게 해|키워|올려|높여|크게 해)(?: ?(?:줘|주세요|줄래))?$");
    static const regex ko_unmute("^(?:음소거 (?:해제|꺼|풀어)(?: ?해)?|소리 (?:다시 )?켜)(?: ?(?:줘|주세요|줄래))?$");
    static const regex ko_mute("^(?:음소거(?: ?해| ?켜)?|소리 (?:좀 )?꺼|무음(?:으로)?(?: ?해)?)(?: ?(?:줘|주세요|줄래))?$");
    const std::string core = koCore(s);
    if (std::regex_match(core, m, ko_level)) return level(std::stoi(m[1].str()));
    if (std::regex_match(s, m, ko_by)) {
        const std::string v = m[1].str();
        return by(v == "줄여" || v == "낮춰" || v == "작게 해" ? -10 : 10);
    }
    if (std::regex_match(s, ko_unmute)) return mute(false);
    if (std::regex_match(s, ko_mute)) return mute(true);
    return std::nullopt;
}

// "pause the music", "next song", "what's playing?"; "노래 멈춰", "다음 곡", "지금 나오는 노래
// 뭐야?": the player that is open, as the keyboard's media keys. Not "play some jazz": what
// to play is the model's to work out.
std::optional<QuickCommand> music(const std::string& s) {
    const auto does = [](const char* action) {
        QuickCommand q;
        q.tool = "control_music";
        q.args.set("action", action);
        return q;
    };
    static const regex en_pause("^(?:pause|stop)(?: the| my| this)? (?:music|song|track|playback)$");
    static const regex en_play("^(?:play|resume|continue|unpause)(?: the| my)? (?:music|song|playback)$");
    static const regex en_next1("^(?:next|skip)(?: the| this)? (?:song|track)$");
    static const regex en_next2("^(?:play|go to|skip to) (?:the )?next (?:song|track|one)$");
    static const regex en_prev1("^(?:previous|last) (?:song|track)$");
    static const regex en_prev2("^(?:play|go to|go back to) (?:the )?(?:previous|last) (?:song|track|one)$");
    static const regex en_now1("^what(?:'s| is) (?:playing|this song|this track|that song)(?: right)?$");   // ("now" at the end is gone already)
    static const regex en_now2("^(?:what|which) (?:song|track|music) is (?:this|that|playing|on)(?: right)?$");
    if (std::regex_match(s, en_pause) || s == "pause") return does("pause");
    if (std::regex_match(s, en_play) || s == "resume") return does("play");
    if (std::regex_match(s, en_next1) || std::regex_match(s, en_next2) || s == "skip this" || s == "skip this one") return does("next");
    if (std::regex_match(s, en_prev1) || std::regex_match(s, en_prev2) || s == "go back a song") return does("previous");
    if (std::regex_match(s, en_now1) || std::regex_match(s, en_now2) || s == "what am i listening to") return does("now_playing");
    // Korean
    static const std::string ask = "(?: ?(?:줘|주세요|줄래|줄래요))?$";
    static const regex ko_pause("^(?:노래|음악|곡)(?:을|를)? ?(?:좀 |잠깐 )?(?:멈춰|꺼|정지해|정지|일시 ?정지해|일시 ?정지|중지해|그만 ?틀어|그만)" + ask);
    static const regex ko_play1("^(?:노래|음악)(?:을|를)? ?(?:다시 |계속 |이어서 )?(?:틀어|재생해|재생|켜)" + ask);
    static const regex ko_play2("^(?:다시|계속|이어서) ?(?:재생해|재생|틀어)" + ask);
    static const std::string go = "(?:으로|로)?(?: ?(?:틀어|넘겨|넘어가|재생해|재생))?" + ask;
    static const regex ko_next("^다음 ?(?:곡|노래|트랙)" + go);
    static const regex ko_prev("^(?:이전|앞) ?(?:곡|노래|트랙)" + go);
    static const regex ko_now1("^(?:지금 |이 |이거 )?(?:나오는 |재생 ?중인 |틀어 ?놓은 |듣는 |듣고 ?있는 )?(?:노래|곡|음악)(?:이|가|은|는)? ?"
                               "(?:제목(?:이|은)? ?)?(?:뭐야|뭐지|뭐예요|뭐에요|뭔가요|뭔지 ?알려 ?줘|뭔지 ?알려 ?주세요)$");
    static const regex ko_now2("^(?:이거 |이게 |지금 )?무슨 ?(?:노래|곡)(?:야|이야|예요|이에요|지|인가요)$");
    if (std::regex_match(s, ko_pause)) return does("pause");
    if (std::regex_match(s, ko_play1) || std::regex_match(s, ko_play2)) return does("play");
    if (std::regex_match(s, ko_next)) return does("next");
    if (std::regex_match(s, ko_prev)) return does("previous");
    if (std::regex_match(s, ko_now1) || std::regex_match(s, ko_now2)) return does("now_playing");
    return std::nullopt;
}

std::optional<QuickCommand> setting(const std::string& s) {
    const auto make = [](const char* setting, Json value) {
        QuickCommand q;
        q.tool = "change_setting";
        q.args.set("setting", setting);
        q.args.set("value", std::move(value));
        return q;
    };
    smatch m;
    static const regex en_onoff1("^(?:turn |switch )?(on|off) (?:the )?(dark mode|bluetooth)$");
    static const regex en_onoff2("^(?:turn |switch )?(?:the )?(dark mode|bluetooth) (on|off)$");
    static const regex en_able("^(enable|disable) (dark mode|bluetooth)$");
    static const regex en_mode("^(?:switch to|use|go to|change to) (dark|light) mode$");
    static const regex en_bright("^(?:set |change |turn |put )?(?:the )?(?:screen )?brightness (?:to |at )?(\\d{1,3}) ?(?:%|percent)?$");
    const auto key = [](const std::string& what) { return what == "dark mode" ? "dark_mode" : "bluetooth"; };
    if (std::regex_match(s, m, en_onoff1)) return std::optional(make(key(m[2].str()), m[1].str()));
    if (std::regex_match(s, m, en_onoff2)) return std::optional(make(key(m[1].str()), m[2].str()));
    if (std::regex_match(s, m, en_able)) return std::optional(make(key(m[2].str()), m[1].str() == "enable" ? "on" : "off"));
    if (std::regex_match(s, m, en_mode)) return std::optional(make("dark_mode", m[1].str() == "dark" ? "on" : "off"));
    if (std::regex_match(s, m, en_bright)) {
        const int n = std::stoi(m[1].str());
        if (n > 100) return std::nullopt;
        return std::optional(make("brightness", std::to_string(n)));
    }
    // Korean
    static const regex ko_dark("^(?:다크 ?모드|어두운 모드|다크 ?테마)(?:를|로)? (켜|꺼|바꿔|전환해)(?: ?(?:줘|주세요|줄래))?$");
    static const regex ko_light("^(?:라이트 ?모드|밝은 모드)(?:로)? (?:바꿔|전환해|켜)(?: ?(?:줘|주세요|줄래))?$");
    static const regex ko_bt("^블루투스(?:를)? (켜|꺼)(?: ?(?:줘|주세요|줄래))?$");
    static const regex ko_bright("^(?:화면 )?밝기(?:를)? (\\d{1,3}) ?(?:%|퍼센트)?(?:으로|로)?$");
    if (std::regex_match(s, m, ko_dark)) return std::optional(make("dark_mode", m[1].str() == "꺼" ? "off" : "on"));
    if (std::regex_match(s, ko_light)) return std::optional(make("dark_mode", "off"));
    if (std::regex_match(s, m, ko_bt)) return std::optional(make("bluetooth", m[1].str() == "켜" ? "on" : "off"));
    const std::string core = koCore(s);
    if (std::regex_match(core, m, ko_bright)) {
        const int n = std::stoi(m[1].str());
        if (n > 100) return std::nullopt;
        return std::optional(make("brightness", std::to_string(n)));
    }
    return std::nullopt;
}

std::optional<QuickCommand> weather(const std::string& s) {
    static const regex en("^(?:(?:what's|what is|how's|how is) )?(?:the )?weather(?: like)?(?: (?:today|now|right now|outside|this morning))?$");
    static const regex en_umbrella("^(?:do i need|should i (?:take|bring)) (?:an |my )?umbrella(?: today)?$");
    static const regex ko("^(?:오늘 |지금 |현재 |바깥 )?날씨(?:가|는)?(?: (?:좀 )?(?:어때|어때요|어떄|알려줘|알려 줘|알려주세요|어떤지 알려줘))?$");
    static const regex ko_umbrella("^(?:오늘 )?우산(?: ?(?:필요해|필요할까|챙겨야 해|챙겨야 할까|가져가야 해|가져가야 할까))$");
    if (std::regex_match(s, en) || std::regex_match(s, en_umbrella) || std::regex_match(s, ko) ||
        std::regex_match(s, ko_umbrella)) {
        QuickCommand q;
        q.kind = QuickCommand::Kind::Look;
        q.tool = "get_weather";
        return q;
    }
    return std::nullopt;
}

// "Good morning", "What's my day like?", "brief me"; "좋은 아침", "오늘 하루 어때?",
// "아침 브리핑 해 줘". The day at once: the weather, today's calendar (reminders are in
// it) and the notifications missed. All said here (morningSaid).
std::optional<QuickCommand> morning(const std::string& s) {
    static const regex en(
        "^(?:good morning|morning|good afternoon|good evening)(?:,? [a-z]+)?$|"
        "^(?:what's|what is|whats|how's|how is) my day(?: (?:like|looking|look like|going to be like|today))?$|"
        "^how does my day look(?: like)?(?: today)?$|^what does my day look like(?: today)?$|"
        "^(?:brief me|catch me up|give me (?:my |the |a )?(?:rundown|briefing|brief|summary))(?: for (?:today|the day))?$|"
        "^(?:(?:my|the|a) )?(?:morning|daily|day's) (?:summary|briefing|brief|rundown)$|"
        "^(?:give me|read|tell me|what's|what is)(?: me)? (?:my|the) (?:morning|daily) (?:summary|briefing|brief|rundown)$|"
        "^(?:summarize|sum up|plan) my day$");
    static const regex ko(
        "^(?:좋은 아침|굿모닝|굿 모닝)(?:이야|이에요|입니다|요)?$|"
        "^(?:오늘 )?하루(?:가|는)? ?(?:어때|어때요|어떻게 돼|어떻게 돼요|어떨까|알려 ?줘|알려 ?주세요|요약해 ?줘|요약해 ?주세요|정리해 ?줘|정리해 ?주세요)$|"
        "^(?:오늘|아침|하루|오늘 하루)(?:의)? (?:브리핑|요약)(?: ?(?:해 ?줘|해 ?주세요|알려 ?줘|보여 ?줘|부탁해))?$|"
        "^브리핑(?: ?(?:해 ?줘|해 ?주세요))?$");
    if (!std::regex_match(s, en) && !std::regex_match(s, ko)) return std::nullopt;
    QuickCommand q;
    q.tool = "morning_summary";
    return q;
}

// ── The calendar: days and times as said ─────────────────────────────────────
// "tomorrow", "this Friday", "next Monday", "December 25", "this week"; "내일",
// "이번 주 금요일", "다음 주 월요일", "12월 25일", "이번 주말". Weeks start on Monday.

constexpr const char* kWeekdayEn[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
constexpr const char* kWeekdayKo[] = {"일요일", "월요일", "화요일", "수요일", "목요일", "금요일", "토요일"};
constexpr const char* kMonthEn[] = {"January", "February", "March", "April", "May", "June", "July",
                                    "August", "September", "October", "November", "December"};

int todayOf(std::time_t now) {
    struct tm lt{};
    localtime_r(&now, &lt);
    return personal::dayOf(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
}
int mondayOf(int day) { return day - (personal::weekdayOf(day) + 6) % 7; }

// "Friday, December 26"; "12월 26일 금요일".
std::string dateEn(int day) {
    const auto d = personal::dateOf(day);
    return std::string(kWeekdayEn[personal::weekdayOf(day)]) + ", " + kMonthEn[d.month - 1] + " " + std::to_string(d.day);
}
std::string dateKo(int day) {
    const auto d = personal::dateOf(day);
    return std::to_string(d.month) + "월 " + std::to_string(d.day) + "일 " + kWeekdayKo[personal::weekdayOf(day)];
}

// One space between words, none at the ends.
void tidy(std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    s = out;
}

// The first match of r taken out of s: its groups ("" for one that didn't take part).
std::optional<std::vector<std::string>> cut(std::string& s, const regex& r) {
    smatch m;
    if (!std::regex_search(s, m, r)) return std::nullopt;
    std::vector<std::string> g;
    for (size_t i = 0; i < m.size(); ++i) g.push_back(m[i].matched ? m[i].str() : "");
    s = m.prefix().str() + " " + m.suffix().str();
    tidy(s);
    return g;
}

int weekdayNamed(const std::string& w) {   // "friday", "금" → 5
    static const char* en[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
    static const char* ko[] = {"일", "월", "화", "수", "목", "금", "토"};
    for (int i = 0; i < 7; ++i) if (w == en[i] || w == ko[i]) return i;
    return -1;
}
int monthNamed(const std::string& m) {     // "dec", "december" → 12
    static const char* en[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    for (int i = 0; i < 12; ++i) if (m.rfind(en[i], 0) == 0) return i + 1;
    return 0;
}

// The days said, and when in the day ("tomorrow morning", "tonight").
struct Days {
    int from = 0, to = 0;
    std::string en, ko;                 // how to say them back
    enum Part { None, Morning, Noon, Afternoon, Evening, Night } part = None;
};

Days oneDay(int day, int today, Days::Part part = Days::None) {
    Days d;
    d.from = d.to = day;
    d.part = part;
    if (day == today) { d.en = "today"; d.ko = "오늘"; }
    else if (day == today + 1) { d.en = "tomorrow"; d.ko = "내일"; }
    else if (day == today + 2) { d.en = "the day after tomorrow"; d.ko = "모레"; }
    else { d.en = "on " + dateEn(day); d.ko = dateKo(day); }
    return d;
}

Days::Part partNamed(const std::string& p) {
    if (p == "morning" || p == "아침" || p == "오전" || p == "새벽") return Days::Morning;
    if (p == "점심" || p == "낮") return Days::Noon;
    if (p == "afternoon" || p == "오후") return Days::Afternoon;
    if (p == "evening" || p == "저녁") return Days::Evening;
    if (p == "night" || p == "밤") return Days::Night;
    return Days::None;
}

// The day the month and day name: this year's, or next year's once it's gone.
std::optional<int> monthDay(int month, int day, int today) {
    const auto t = personal::dateOf(today);
    for (int y : {t.year, t.year + 1})
        if (personal::validDate(y, month, day) && personal::dayOf(y, month, day) >= today) return personal::dayOf(y, month, day);
    return std::nullopt;
}

// Takes the days said out of s. `ranges`: a week or a weekend will do too.
std::optional<Days> takeDays(std::string& s, int today, bool ranges) {
    static const std::string end = "(?= |$)";
    static const std::string ko_end = "(?:에|에는|엔|은|는|의|도)?(?= |$)";
    static const regex en_after("(?:^| )(?:on |for )?the day after tomorrow" + end);
    static const regex en_tomorrow("(?:^| )(?:for )?tomorrow(?: (morning|afternoon|evening|night))?" + end);
    static const regex en_today("(?:^| )(?:(?:for |on )?today(?: (morning|afternoon|evening))?|this (morning|afternoon|evening)|(tonight))" + end);
    static const regex en_weekday("(?:^| )(?:on |for )?(this coming |this |coming |next )?(monday|tuesday|wednesday|thursday|friday|saturday|sunday)(?: (morning|afternoon|evening|night))?" + end);
    static const regex en_month_day("(?:^| )(?:on |for )?(jan|feb|mar|apr|may|jun|jul|aug|sep|oct|nov|dec)[a-z]*\\.? (\\d{1,2})(?:st|nd|rd|th)?" + end);
    static const regex en_day_month("(?:^| )(?:on |for )?the (\\d{1,2})(?:st|nd|rd|th)?(?: of (jan|feb|mar|apr|may|jun|jul|aug|sep|oct|nov|dec)[a-z]*)?" + end);
    static const regex en_week("(?:^| )(?:for |during )?(this|next) week" + end);
    static const regex en_weekend("(?:^| )(?:on |for |over |at )?(this|next|the) weekend" + end);
    static const regex ko_rel("(?:^| )(오늘|내일 ?모레|내일|모레|글피)" + ko_end);
    static const regex ko_weekday("(?:^| )(?:(이번 ?주|다음 ?주|담주|다다음 ?주) )?(월|화|수|목|금|토|일)요일" + ko_end);
    static const regex ko_month_day("(?:^| )(\\d{1,2}) ?월 ?(\\d{1,2}) ?일" + ko_end);
    static const regex ko_day("(?:^| )(\\d{1,2}) ?일" + ko_end);
    static const regex ko_weekend("(?:^| )(이번 ?주말|다음 ?주말|주말)" + ko_end);
    static const regex ko_week("(?:^| )(이번 ?주|다음 ?주|담주)" + ko_end);

    const int monday = mondayOf(today);
    if (cut(s, en_after)) return oneDay(today + 2, today);
    if (auto g = cut(s, en_tomorrow)) return oneDay(today + 1, today, partNamed((*g)[1]));
    if (auto g = cut(s, en_today))
        return oneDay(today, today, !(*g)[3].empty() ? Days::Night : partNamed((*g)[1] + (*g)[2]));
    if (auto g = cut(s, en_weekday)) {
        const int w = (weekdayNamed((*g)[2]) + 6) % 7;   // from Monday
        const int day = (*g)[1] == "next " ? monday + 7 + w : today + (w - (today - monday) + 7) % 7;
        return oneDay(day, today, partNamed((*g)[3]));
    }
    if (auto g = cut(s, en_month_day)) {
        const auto day = monthDay(monthNamed((*g)[1]), std::stoi((*g)[2]), today);
        return day ? std::optional(oneDay(*day, today)) : std::nullopt;
    }
    if (auto g = cut(s, en_day_month)) {
        const int n = std::stoi((*g)[1]);
        std::optional<int> day;
        if (!(*g)[2].empty()) {
            day = monthDay(monthNamed((*g)[2]), n, today);
        } else {   // "the 25th": this month's, or next month's once it's gone
            auto t = personal::dateOf(today);
            day = monthDay(t.month, n, today);
            if (!day || *day >= today + 62) day = monthDay(t.month % 12 + 1, n, today);
        }
        return day ? std::optional(oneDay(*day, today)) : std::nullopt;
    }
    if (auto g = cut(s, ko_rel)) {
        const std::string& w = (*g)[1];
        return oneDay(today + (w == "오늘" ? 0 : w == "내일" ? 1 : w == "글피" ? 3 : 2), today);
    }
    if (auto g = cut(s, ko_weekday)) {
        const std::string& wk = (*g)[1];
        const int w = (weekdayNamed((*g)[2]) + 6) % 7;
        const int weeks = wk.empty() ? -1 : wk.rfind("다다음", 0) == 0 ? 2 : wk.rfind("이번", 0) == 0 ? 0 : 1;
        const int day = weeks < 0 ? today + (w - (today - monday) + 7) % 7 : monday + 7 * weeks + w;
        return oneDay(day, today);
    }
    if (auto g = cut(s, ko_month_day)) {
        const auto day = monthDay(std::stoi((*g)[1]), std::stoi((*g)[2]), today);
        return day ? std::optional(oneDay(*day, today)) : std::nullopt;
    }
    if (auto g = cut(s, ko_day)) {
        const auto t = personal::dateOf(today);
        auto day = monthDay(t.month, std::stoi((*g)[1]), today);
        if (!day || *day >= today + 62) day = monthDay(t.month % 12 + 1, std::stoi((*g)[1]), today);
        return day ? std::optional(oneDay(*day, today)) : std::nullopt;
    }
    if (!ranges) return std::nullopt;
    const auto range = [](int from, int to, std::string en, std::string ko) {
        Days d;
        d.from = from;
        d.to = to;
        d.en = std::move(en);
        d.ko = std::move(ko);
        return d;
    };
    if (auto g = cut(s, en_weekend)) {
        const bool next = (*g)[1] == "next";
        return range(monday + 5 + (next ? 7 : 0), monday + 6 + (next ? 7 : 0), next ? "next weekend" : "this weekend", next ? "다음 주말" : "이번 주말");
    }
    if (auto g = cut(s, en_week)) {
        const bool next = (*g)[1] == "next";
        return next ? range(monday + 7, monday + 13, "next week", "다음 주") : range(monday, monday + 6, "this week", "이번 주");
    }
    if (auto g = cut(s, ko_weekend)) {
        const bool next = (*g)[1].rfind("다음", 0) == 0;
        return range(monday + 5 + (next ? 7 : 0), monday + 6 + (next ? 7 : 0), next ? "next weekend" : "this weekend", next ? "다음 주말" : "이번 주말");
    }
    if (auto g = cut(s, ko_week)) {
        const bool next = (*g)[1].rfind("이번", 0) != 0;
        return next ? range(monday + 7, monday + 13, "next week", "다음 주") : range(monday, monday + 6, "this week", "이번 주");
    }
    return std::nullopt;
}

// The hour of "3" as said: "3 pm", "오후 3시", "3 in the afternoon", or a guess for a
// bare one (1 to 6: the afternoon; 7 to 11: the morning). -1: no such hour.
int hourOf(int h, const std::string& marker, Days::Part part) {
    if (h > 23) return -1;
    if (h > 12 || h == 0) return h;
    if (marker == "am" || marker == "a.m.") return h == 12 ? 0 : h;
    if (marker == "pm" || marker == "p.m.") return h == 12 ? 12 : h + 12;
    const Days::Part p = partNamed(marker) != Days::None ? partNamed(marker) : part;
    switch (p) {
    case Days::Morning: return h == 12 ? 0 : h;
    case Days::Afternoon:
    case Days::Evening: return h == 12 ? 12 : h + 12;
    case Days::Night: return h == 12 ? 0 : h >= 6 ? h + 12 : h;    // 밤 9시: 21; 밤 2시: 2
    case Days::Noon: return h >= 11 ? h : h + 12;                  // 낮 12시, 낮 2시
    default: return h == 12 ? 12 : h <= 6 ? h + 12 : h;
    }
}

struct Clock { int h = -1, m = 0; };

// Takes the time said out of s: "at 3", "3:30 pm", "noon"; "오후 3시 반", "15:30".
std::optional<Clock> takeTime(std::string& s, Days::Part part) {
    static const regex en_marked("(?:^| )(?:at |from )?(\\d{1,2})(?::(\\d{2}))? ?(am|pm|a\\.m\\.|p\\.m\\.|o'clock)(?= |$)");
    static const regex en_at("(?:^| )(?:at|from) (\\d{1,2})(?::(\\d{2}))?(?= |$)");
    static const regex colon("(?:^| )(?:at |from )?(\\d{1,2}):(\\d{2})(?:에|부터)?(?= |$)");
    static const regex en_noon("(?:^| )(?:at )?(noon|midday|midnight)(?= |$)");
    static const regex ko("(?:^| )(?:(오전|오후|아침|점심|저녁|밤|새벽|낮) ?)?(\\d{1,2}) ?시(?: ?(반)| ?(\\d{1,2}) ?분)?(?:에|부터)?(?= |$)");
    static const regex ko_marked_colon("(?:^| )(오전|오후) ?(\\d{1,2}):(\\d{2})(?:에|부터)?(?= |$)");
    static const regex ko_noon("(?:^| )(정오|자정)(?:에)?(?= |$)");
    const auto at = [](int h, int m) -> std::optional<Clock> {
        if (h < 0 || h > 23 || m < 0 || m > 59) return std::nullopt;
        return Clock{h, m};
    };
    if (auto g = cut(s, en_marked))
        return at(hourOf(std::stoi((*g)[1]), (*g)[3], part), (*g)[2].empty() ? 0 : std::stoi((*g)[2]));
    if (auto g = cut(s, ko_marked_colon))
        return at(hourOf(std::stoi((*g)[2]), (*g)[1], part), std::stoi((*g)[3]));
    if (auto g = cut(s, colon)) {
        const int h = std::stoi((*g)[1]);
        return at(h > 12 ? h : hourOf(h, "", part), std::stoi((*g)[2]));
    }
    if (auto g = cut(s, en_at)) return at(hourOf(std::stoi((*g)[1]), "", part), (*g)[2].empty() ? 0 : std::stoi((*g)[2]));
    if (auto g = cut(s, en_noon)) return Clock{(*g)[1] == "midnight" ? 0 : 12, 0};
    if (auto g = cut(s, ko_noon)) return Clock{(*g)[1] == "자정" ? 0 : 12, 0};
    if (auto g = cut(s, ko))
        return at(hourOf(std::stoi((*g)[2]), (*g)[1], part), !(*g)[3].empty() ? 30 : (*g)[4].empty() ? 0 : std::stoi((*g)[4]));
    return std::nullopt;
}

std::optional<QuickCommand> alarm(const std::string& s) {
    const auto make = [](int h, int m, const std::string& repeat) -> std::optional<QuickCommand> {
        if (h < 0 || h > 23 || m < 0 || m > 59) return std::nullopt;
        QuickCommand q;
        q.tool = "set_alarm";
        q.args.set("time", hhmm(h, m));
        q.args.set("repeat", repeat);
        q.args.set("label", "");
        return q;
    };
    smatch m;
    static const regex en(
        "^(?:(?:set |add )?(?:an |the |my )?alarm(?: for| at)?|wake me(?: up)?(?: at)?) (\\d{1,2})(?::(\\d{2}))? ?(am|pm|a\\.m\\.|p\\.m\\.)?"
        "(?: (tomorrow|today|tonight|tomorrow morning|tomorrow evening|tomorrow night|in the morning|in the afternoon|in the evening|at night))?"
        "(?: (every day|daily|on weekdays|weekdays|every weekday|on weekends|weekends|every weekend))?$");
    if (std::regex_match(s, m, en)) {
        int h = std::stoi(m[1].str());
        const int mi = m[2].matched ? std::stoi(m[2].str()) : 0;
        const std::string ap = m[3].str();
        if (!ap.empty()) {
            if (h < 1 || h > 12) return std::nullopt;
            if (ap[0] == 'p' && h != 12) h += 12;
            if (ap[0] == 'a' && h == 12) h = 0;
        } else if (const std::string when = m[4].str(); !when.empty()) {   // ("7 tonight" is 19:00; "7 tomorrow", 07:00)
            const Days::Part part = when == "tonight" ? Days::Night : partNamed(when.substr(when.rfind(' ') + 1));
            if (part != Days::None) h = hourOf(h, "", part);
        }
        const std::string r = m[5].str();
        const std::string repeat = r.empty() ? "once"
                                   : r.find("weekend") != std::string::npos ? "weekends"
                                   : r.find("weekday") != std::string::npos ? "weekdays"
                                                                            : "every day";
        return make(h, mi, repeat);
    }
    // Korean: "[평일] [아침] 6시 50분[에] 알람", "알람 7시", "7시 반에 깨워줘"
    std::string c = koCore(s);
    static const regex wake("^(.+?) ?깨워(?: ?(?:줘|주세요|줄래))?$");
    static const regex ko_alarm1("^(.+?) ?알람$");
    static const regex ko_alarm2("^알람 (.+)$");
    std::string when;
    if (std::regex_match(c, m, wake) || std::regex_match(c, m, ko_alarm1) || std::regex_match(c, m, ko_alarm2))
        when = m[1].str();
    else
        return std::nullopt;
    static const regex ko(
        "^(?:(매일|평일|주말|평일마다|주말마다|주중|매일매일) )?(?:(?:내일|오늘) )?(?:(아침|오전|오후|저녁|밤|새벽) ?)?"
        "(\\d{1,2}) ?시(?: ?(\\d{1,2}) ?분| ?(반))?(?:에)?(?: (?:매일|평일|주말)(?:마다)?)?$");
    if (!std::regex_match(when, m, ko)) return std::nullopt;
    int h = std::stoi(m[3].str());
    const int mi = m[4].matched ? std::stoi(m[4].str()) : m[5].matched ? 30 : 0;
    if (m[2].matched) h = hourOf(h, m[2].str(), Days::None);   // (밤 12시 is midnight, 밤 2시 is 02:00)
    const std::string r = m[1].str();
    // (a repeat may come after the time too: "6시 50분 평일")
    const std::string rest = when.substr(when.rfind(' ') == std::string::npos ? 0 : when.rfind(' ') + 1);
    std::string repeat = "once";
    if (r.rfind("평일", 0) == 0 || r == "주중" || rest.rfind("평일", 0) == 0) repeat = "weekdays";
    else if (r.rfind("주말", 0) == 0 || rest.rfind("주말", 0) == 0) repeat = "weekends";
    else if (r.rfind("매일", 0) == 0 || rest.rfind("매일", 0) == 0) repeat = "every day";
    return make(h, mi, repeat);
}

// "Tonight at midnight", "오늘 밤 2시": the small hours said as a night's belong to the next day.
// `minute_now`: it's today's small hours already, and they're still to come (-1: not known).
int nightsDay(const std::string& question, int day, int at, int today, int minute_now = -1) {
    static const regex night("(?:^| )(?:tonight|(?:tomorrow|(?:mon|tues|wednes|thurs|fri|satur|sun)day) night|at night)(?= |$)|밤");
    static const regex midnight("(?:^| )midnight(?= |$)|자정");
    if (at < 0 || at >= 6 * 60) return day;
    if (!std::regex_search(question, night) && !(day == today && std::regex_search(question, midnight))) return day;
    return day == today && minute_now >= 0 && minute_now < at ? day : day + 1;
}

// When in the day, said with no hour ("tomorrow evening", "내일 저녁에"): 9, 12, 3, 6 or 8 o'clock.
std::optional<Clock> partTime(std::string& s, Days::Part part) {
    static const regex ko_part("(?:^| )(아침|점심|오후|저녁|밤)(?:에)?(?= |$)");
    if (auto g = cut(s, ko_part)) part = partNamed((*g)[1]);
    switch (part) {
    case Days::Morning: return Clock{9, 0};
    case Days::Noon: return Clock{12, 0};
    case Days::Afternoon: return Clock{15, 0};
    case Days::Evening: return Clock{18, 0};
    case Days::Night: return Clock{20, 0};
    default: return std::nullopt;
    }
}

// "What's on tomorrow?", "Am I free next Monday?", "내일 일정 알려줘", "이번 주 일정 뭐야?".
std::optional<QuickCommand> calendarLook(const std::string& question, int today) {
    std::string s = question;
    const auto days = takeDays(s, today, true);
    if (!days) return std::nullopt;
    static const regex en(
        "^(?:what's|what is|whats)(?: (?:on|happening|planned))?(?: (?:my|the) (?:calendar|schedule|agenda))?(?: (?:like|for|on))?$|"
        "^(?:what's|what is|whats) (?:my|the) (?:calendar|schedule|agenda|plan|plans)(?: (?:like|for|on))?$|"
        "^what (?:do|did) i have(?: (?:on|going on|planned|scheduled|on my calendar))?$|"
        "^what have i got(?: on)?$|"
        "^what are my (?:plans|events|appointments|meetings)$|"
        "^(?:do i have|have i got|is there|are there) (?:anything|any events|any meetings|any appointments|any plans|something)(?: (?:on|planned|scheduled|on my calendar|in my calendar))?$|"
        "^(?:show|read|check|tell)(?: me)? (?:my |the )?(?:calendar|schedule|agenda|events|appointments|plans)(?: for)?$|"
        "^am i (?:free|busy)$|^any (?:events|meetings|appointments|plans)$|^my (?:calendar|schedule|agenda)$");
    static const regex ko(
        "^(?:(?:나|내|제) )?(?:(?:일정|약속|스케줄|계획)(?:이|은|는|을|를)?)?(?: ?(?:뭐야|뭐예요|뭐에요|뭐지|뭐 ?있어|뭐 ?있어요|뭐 ?있지|뭐 ?있나|"
        "있어|있어요|있나|있니|있나요|있는지 알려 ?줘|알려 ?줘|알려 ?주세요|알려 ?줄래|보여 ?줘|보여 ?주세요|확인해 ?줘|확인해 ?주세요|어때|어때요|어떻게 돼|어떻게 돼요))?$");
    static const regex ko_said("(?:일정|약속|스케줄|계획|뭐 ?있)");
    tidy(s);
    const bool ko_ok = std::regex_match(s, ko) && std::regex_search(s, ko_said);   // not a bare "내일"
    if (!std::regex_match(s, en) && !ko_ok) return std::nullopt;
    QuickCommand q;
    q.tool = "list_calendar_events";
    q.args.set("from_date", personal::dayText(days->from));
    q.args.set("to_date", personal::dayText(days->to));
    q.when_en = days->en;
    q.when_ko = days->ko;
    return q;
}

// "Add dentist Friday at 3", "Schedule lunch with Sam next Monday at noon";
// "내일 오후 3시에 치과 추가해 줘", "다음 주 월요일에 회의 잡아 줘". The day must be said.
std::optional<QuickCommand> calendarAdd(const std::string& question, const std::string& original, int today, int minute_now) {
    static const regex en_verb("^(add|schedule|put|book|create|make|set up|plan) (.+)$");
    static const regex en_calendar("(?:^| )(?:to|on|in|into) (?:my |the )?(?:calendar|schedule|agenda)(?= |$)");
    static const regex en_event("^(?:an? )?(?:new )?(?:calendar )?(?:event|appointment|entry)(?: (?:called|named|titled|for))? ");
    static const regex ko_verb(
        "^(.+?) ?(?:추가|등록|저장|넣어|잡아|만들어)(?: ?(?:해|해 ?줘|해 ?주세요|해 ?줄래|해 ?줄래요|줘|주세요|줄래|해요|하자|놔 ?줘|둬|둬 ?줘))?$");
    static const regex ko_calendar("(?:^| )(?:캘린더|달력|일정표)(?:에|에다|에다가)?(?= |$)");
    static const regex ko_tail("(?: ?(?:일정|약속|스케줄|이벤트))?(?:을|를|으로|로|이|가)?$");
    static const regex not_calendar("(?:^| )(?:list|note|notes|reminder|reminders|cart|playlist)(?= |$)| (?:to|until|till) \\d");

    std::string body;
    bool en = false;
    smatch m;
    if (std::regex_match(question, m, en_verb)) {
        en = true;
        body = m[2].str();
        const std::string verb = m[1].str();
        const bool said_calendar = static_cast<bool>(cut(body, en_calendar));
        if (!said_calendar && verb != "add" && verb != "schedule" && verb != "book") return std::nullopt;
        body = std::regex_replace(body, en_event, "");
    } else if (std::regex_match(question, m, ko_verb)) {
        body = m[1].str();
        cut(body, ko_calendar);
    } else {
        return std::nullopt;
    }
    if (std::regex_search(body, not_calendar)) return std::nullopt;
    auto days = takeDays(body, today, false);
    if (!days) return std::nullopt;
    auto time = takeTime(body, days->part);
    if (!time) time = partTime(body, days->part);
    if (time) days = oneDay(nightsDay(question, days->from, time->h * 60 + time->m, today, minute_now), today, days->part);
    std::string title = body;
    if (en) {
        static const regex article("^(?:a|an|the) ");
        title = std::regex_replace(title, article, "");
        static const regex on_end(" (?:on|at|for)$");
        title = std::regex_replace(title, on_end, "");
    } else {
        title = std::regex_replace(title, ko_tail, "");
        static const regex lead_ko("^(?:에|에는) ");
        title = std::regex_replace(title, lead_ko, "");
    }
    tidy(title);
    if (title.empty() || title.size() > 60 || title.find_first_of("0123456789") != std::string::npos) return std::nullopt;
    static const regex clock_words("(?:^| )(?:alarm|timer|reminder|알람|타이머|알림)(?= |$)");
    if (std::regex_search(title, clock_words)) return std::nullopt;   // (Clock's, or the model's)
    if (en) {   // as it was written: "Lunch with Sam"
        std::string low = original;
        for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (const auto at = low.find(title); at != std::string::npos) title = original.substr(at, title.size());
        if (title[0] >= 'a' && title[0] <= 'z') title[0] = static_cast<char>(title[0] - 'a' + 'A');
    }
    QuickCommand q;
    q.tool = "add_calendar_event";
    q.args.set("title", title);
    q.args.set("date", personal::dayText(days->from));
    q.args.set("start_time", time ? hhmm(time->h, time->m) : std::string());
    q.args.set("end_time", "");
    q.args.set("location", "");
    q.args.set("reminder_minutes", 0);
    q.when_en = days->en;
    q.when_ko = days->ko;
    return q;
}

// ── What to remember (memory.h) ──────────────────────────────────────────────

// The words as they were written ("Sam", not "sam"), found in the question again:
// as normal() changed it, but for the case.
std::string asWritten(const std::string& original, const std::string& lower) {
    std::string o;
    for (size_t i = 0; i < original.size(); ++i) {
        char c = original[i];
        if (original.compare(i, 3, "\u2019") == 0) { o += '\''; i += 2; continue; }
        if (c == '-' || c == '\t' || c == '\n' || c == '\r') c = ' ';
        if (c == ' ' && (o.empty() || o.back() == ' ')) continue;
        o += c;
    }
    std::string low = o;
    for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    const auto at = low.find(lower);
    return at == std::string::npos ? lower : o.substr(at, lower.size());
}

// "Remember my sister's birthday is May 3", "내 차는 B2에 있어 기억해 줘"; "forget my
// parking spot", "주차 위치 잊어버려"; "forget everything", "다 잊어"; "what do you
// remember?", "뭐 기억하고 있어?". (Not "remember to …": a reminder, the model's;
// "내 생일 기억해?" is a question.)
std::optional<QuickCommand> memoryCommand(const std::string& s, const std::string& original) {
    static const regex en_list(
        "^(?:what do you (?:remember|know)(?: about me)?|what (?:have i|did i) (?:asked|ask|told|tell) you to remember|"
        "what (?:are|were) you (?:asked|told) to remember|(?:show|list|tell)(?: me)? (?:what you remember|everything you remember|your memories))$");
    static const regex ko_list(
        "^(?:(?:나에 ?대해|나에 ?대해서|내 ?대해) )?(?:뭐|뭘|무엇을) (?:기억하고 ?있어|기억하고 ?있어요|기억하고 ?있니|기억해|알고 ?있어|기억하니)$|"
        "^기억하(?:고 ?있는|는) (?:거|것)(?: 다| 전부)?(?: (?:알려 ?줘|보여 ?줘|말해 ?줘|알려 ?주세요|보여 ?주세요))?$");
    static const regex en_all("^forget (?:everything|all of it|all that|it all|all|everything you remember|everything i told you|what i told you)$");
    static const regex ko_all("^(?:기억한 ?(?:거|것) )?(?:다|전부|모두|싹 ?다) (?:잊어|잊어버려|잊어 ?줘|잊어버려 ?줘|잊어 ?주세요|지워 ?줘)$");
    static const regex en_forget("^forget (?:about |that )?(.+)$");
    static const regex ko_forget("^(.+?) ?(?:잊어|잊어버려|잊어 ?줘|잊어버려 ?줘|잊어 ?주세요|잊어버려 ?주세요|기억에서 지워 ?줘)$");
    static const regex en_remember("^(?:remember|don't forget|do not forget) (?:that )?(.+)$");
    static const regex en_not("^(?:to|me|this|that|it|when|where|what|how|who|why|if)(?: |$)");
    static const regex ko_remember1("^(.+?) ?(?:기억해|기억해 ?둬|기억해 ?놔|기억해 ?놓아)(?: ?(?:줘|주세요|줄래|줄래요))?$");
    static const regex ko_remember2("^기억해(?: ?(?:줘|주세요|둬))? (.+)$");
    static const regex ko_remember3("^(.+?) ?잊지 ?(?:마|마요|마세요|말아 ?줘|말아 ?주세요)$");
    static const regex ko_quoted("(?: ?(?:이라고|라고|라는 걸|라는 것을|라는 거))$");
    static const regex ko_not("^(?:뭐|뭘|무엇을|이거|그거|이것|그것|나|날|나를|저|저를|이거 ?좀|그거 ?좀)$");

    const auto make = [](const char* tool, const char* key = nullptr, const std::string& value = "") {
        QuickCommand q;
        q.tool = tool;
        if (key) q.args.set(key, value);
        return q;
    };
    if (std::regex_match(s, en_list) || std::regex_match(s, ko_list)) return make("list_memories");
    if (std::regex_match(s, en_all) || std::regex_match(s, ko_all)) return make("forget_everything");
    smatch m;
    if (std::regex_match(s, m, en_forget)) {
        const std::string about = m[1].str();
        if (about == "it" || about == "that" || about == "about it" || about == "me") return std::nullopt;
        return make("forget", "about", about);
    }
    if (std::regex_match(s, m, ko_forget)) return make("forget", "about", m[1].str());
    // Remembering: what they said, not a question about it.
    std::string trimmed = original;
    while (!trimmed.empty() && std::string(" .!~\n").find(trimmed.back()) != std::string::npos) trimmed.pop_back();
    if (!trimmed.empty() && trimmed.back() == '?') return std::nullopt;
    if (std::regex_match(s, m, en_remember)) {
        const std::string what = m[1].str();
        if (std::regex_search(what, en_not)) return std::nullopt;
        std::string text = asWritten(original, what);
        if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') text[0] = static_cast<char>(text[0] - 'a' + 'A');
        return make("remember", "text", text);
    }
    if (std::regex_match(s, m, ko_remember2) || std::regex_match(s, m, ko_remember1) || std::regex_match(s, m, ko_remember3)) {
        std::string text = std::regex_replace(m[1].str(), ko_quoted, "");
        while (!text.empty() && (text.back() == ' ' || text.back() == ',')) text.pop_back();
        if (text.empty() || std::regex_match(text, ko_not)) return std::nullopt;
        return make("remember", "text", asWritten(original, text));
    }
    return std::nullopt;
}

// "1 hour 30 minutes", "1시간 30분", "30 seconds".
std::string lengthOf(double minutes, bool ko) {
    const long secs = std::lround(minutes * 60);
    const long h = secs / 3600, m = secs / 60 % 60, s = secs % 60;
    std::string out;
    const auto add = [&](long n, const char* one, const char* many, const char* k) {
        if (!n) return;
        if (!out.empty()) out += ' ';
        out += std::to_string(n) + (ko ? k : n == 1 ? one : many);
    };
    add(h, " hour", " hours", "시간");
    add(m, " minute", " minutes", "분");
    add(s, " second", " seconds", "초");
    return out;
}

// "7:30 AM", "오전 7:30".
std::string clockOf(const std::string& time, bool ko) {
    const int h = std::stoi(time.substr(0, 2)), m = std::stoi(time.substr(3, 2));
    char b[16];
    std::snprintf(b, sizeof(b), "%d:%02d", h % 12 == 0 ? 12 : h % 12, m);
    if (ko) return std::string(h < 12 ? "오전 " : "오후 ") + b;
    return std::string(b) + (h < 12 ? " AM" : " PM");
}

// "10 AM", "3:30 PM"; "오전 10시", "오후 3시 30분".
std::string timeSaid(int h, int m, bool ko) {
    const int h12 = h % 12 == 0 ? 12 : h % 12;
    if (ko) return std::string(h < 12 ? "오전 " : "오후 ") + std::to_string(h12) + "시" + (m ? " " + std::to_string(m) + "분" : "");
    char b[16];
    if (m) std::snprintf(b, sizeof(b), "%d:%02d", h12, m);
    else std::snprintf(b, sizeof(b), "%d", h12);
    return std::string(b) + (h < 12 ? " AM" : " PM");
}

// The events list_calendar_events found, read out: "Tomorrow (Wednesday, December 23):
// 10 AM Dentist, all day Mom's birthday."; "내일(12월 23일 수요일) 일정: 오전 10시 치과."
std::string eventsSaid(const QuickCommand& q, const ToolOutput& out, bool ko) {
    const int from = personal::dayFrom(q.args["from_date"].str()), to = personal::dayFrom(q.args["to_date"].str());
    const bool one = from == to;
    std::string head;
    if (ko) head = one && q.when_ko != dateKo(from) ? q.when_ko + "(" + dateKo(from) + ")" : q.when_ko;
    else {
        head = q.when_en.rfind("on ", 0) == 0 ? q.when_en.substr(3) : q.when_en;
        if (one && head != dateEn(from)) head += " (" + dateEn(from) + ")";
        if (!head.empty() && head[0] >= 'a' && head[0] <= 'z') head[0] = static_cast<char>(head[0] - 'a' + 'A');
    }
    static const regex row("^(\\d{4}-\\d{2}-\\d{2}) (?:all day|(\\d{2}):(\\d{2})-\\d{2}:\\d{2}) (.*)$");
    struct Item { int day; std::string said; };
    std::vector<Item> items;
    size_t more = 0;
    size_t at = 0;
    while (at < out.text.size()) {
        size_t nl = out.text.find('\n', at);
        if (nl == std::string::npos) nl = out.text.size();
        const std::string line = out.text.substr(at, nl - at);
        at = nl + 1;
        smatch m;
        if (!std::regex_match(line, m, row)) continue;
        if (items.size() == 10) { ++more; continue; }
        const std::string when = m[2].matched ? timeSaid(std::stoi(m[2].str()), std::stoi(m[3].str()), ko) : (ko ? "종일" : "all day");
        items.push_back({personal::dayFrom(m[1].str()), when + " " + m[4].str()});
    }
    if (const auto gone = out.text.find("\u2026and "); gone != std::string::npos) more += std::strtoul(out.text.c_str() + gone + 7, nullptr, 10);
    if (items.empty()) {
        if (ko) return head + " 일정은 없어요.";
        return "Nothing on your calendar " + q.when_en + ".";
    }
    std::string said = ko ? head + " 일정: " : head + ": ";
    int last_day = INT_MIN;
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        if (!one && it.day != last_day) {
            if (i) said += ". ";
            said += (ko ? dateKo(it.day) + " " : dateEn(it.day) + ", ");
            last_day = it.day;
        } else if (i) {
            said += ", ";
        }
        said += it.said;
    }
    said += ".";
    if (more) said += ko ? " 외 " + std::to_string(more) + "개가 더 있어요." : " And " + std::to_string(more) + " more.";
    return said;
}

}  // namespace

// ── Reminders: a short event in the calendar that tells the person at its start ──

// "in 20 minutes", "in an hour and a half"; "30분 후에", "1시간 뒤에", "10분 있다가".
std::optional<double> takeLater(std::string& s) {
    static const regex en("(?:^| )in (an hour and a half|half an hour|an hour|a minute|"
                          "\\d+(?:\\.\\d+)? ?(?:hours?|hrs?|h)(?: (?:and )?\\d+ ?(?:minutes?|mins?|m))?|\\d+ ?(?:minutes?|mins?|m))(?= |$)");
    static const regex ko("(?:^| )(\\d+ ?시간(?: ?반| ?\\d+ ?분)?|\\d+ ?분|반 ?시간) ?(?:후에?|뒤에?|있다가|이따가?)(?= |$)");
    for (const regex* r : {&en, &ko})
        if (auto g = cut(s, *r)) {
            std::string d = (*g)[1];
            if (d == "반 시간" || d == "반시간") d = "30분";
            if (auto m = minutesIn(d)) return m;
            static const regex sp(" ");
            if (auto m = minutesIn(std::regex_replace(d, sp, ""))) return m;   // ("1 시간 반")
            return std::nullopt;
        }
    return std::nullopt;
}

// How often it's said to be: "every day", "every Monday and Thursday", "on weekdays",
// "every month"; "매일 아침", "매주 월요일", "화요일마다", "평일마다", "매달". Cut out of s.
struct Again {
    std::string repeat;     // add_reminder's: daily, weekdays, weekly, monthly, yearly
    uint8_t days = 0;       // weekly: bit 0 Sunday …; 0 = the first day's
    Days::Part part = Days::None;
};
std::optional<Again> takeAgain(std::string& s) {
    static const std::string en_day = "(?:mon|tues|wednes|thurs|fri|satur|sun)day";
    static const regex en("(?:^| )(every day|everyday|each day|every (morning|evening|night)|each (morning|evening|night)|"
                          "every weekday|on weekdays|every weekend|on weekends|every week|every month|every year|"
                          "every " + en_day + "(?:(?:,? and|,) " + en_day + ")*|on " + en_day + "s(?:(?:,? and|,) " + en_day + "s)*)(?= |$)");
    static const std::string ko_day = "(?:월|화|수|목|금|토|일)요일";
    static const regex ko("(?:^| )(매일(?: (아침|저녁|밤))?|날마다|평일(?:마다|에는|에)?|주말(?:마다|에는|에)?|"
                          "매주(?: (?:" + ko_day + "(?:,| |과 |와 |하고 |이랑 |랑 )?)*" + ko_day + ")?|"
                          "(?:" + ko_day + "(?:,| |과 |와 |하고 |이랑 |랑 )?)*" + ko_day + "마다|매달|매월|매년|해마다)(?:에는|에)?(?= |$)");
    Again a;
    std::string said, part;
    if (auto g = cut(s, en)) {
        said = (*g)[1];
        part = (*g)[2].empty() ? (*g)[3] : (*g)[2];
        static const char* kEn[] = {"sun", "mon", "tues", "wednes", "thurs", "fri", "satur"};
        for (int i = 0; i < 7; ++i) if (said.find(std::string(kEn[i]) + "day") != std::string::npos) a.days |= 1u << i;
        if (a.days) a.repeat = "weekly";
        else if (said.find("weekday") != std::string::npos) a.repeat = "weekdays";
        else if (said.find("weekend") != std::string::npos) { a.repeat = "weekly"; a.days = 0x41; }
        else if (said.find("week") != std::string::npos) a.repeat = "weekly";
        else if (said.find("month") != std::string::npos) a.repeat = "monthly";
        else if (said.find("year") != std::string::npos) a.repeat = "yearly";
        else a.repeat = "daily";
        a.part = part == "morning" ? Days::Morning : part == "evening" ? Days::Evening : part == "night" ? Days::Night : Days::None;
        return a;
    }
    if (auto g = cut(s, ko)) {
        said = (*g)[1];
        part = (*g)[2];
        static const char* kKo[] = {"일요일", "월요일", "화요일", "수요일", "목요일", "금요일", "토요일"};
        for (int i = 0; i < 7; ++i) if (said.find(kKo[i]) != std::string::npos) a.days |= 1u << i;
        if (a.days) a.repeat = "weekly";
        else if (said.rfind("평일", 0) == 0) a.repeat = "weekdays";
        else if (said.rfind("주말", 0) == 0) { a.repeat = "weekly"; a.days = 0x41; }
        else if (said.rfind("매주", 0) == 0) a.repeat = "weekly";
        else if (said.rfind("매달", 0) == 0 || said.rfind("매월", 0) == 0) a.repeat = "monthly";
        else if (said.rfind("매년", 0) == 0 || said.rfind("해마다", 0) == 0) a.repeat = "yearly";
        else a.repeat = "daily";
        a.part = part == "아침" ? Days::Morning : part == "저녁" ? Days::Evening : part == "밤" ? Days::Night : Days::None;
        return a;
    }
    return std::nullopt;
}

// "every Monday and Thursday", "매주 월요일, 목요일"; with day the first.
std::string againSaid(const Again& a, int day, bool ko) {
    if (a.repeat == "daily") return ko ? "매일" : "every day";
    if (a.repeat == "weekdays") return ko ? "평일마다" : "every weekday";
    if (a.repeat == "monthly") {
        const int d = personal::dateOf(day).day;
        if (ko) return "매달 " + std::to_string(d) + "일";
        const char* th = d % 10 == 1 && d != 11 ? "st" : d % 10 == 2 && d != 12 ? "nd" : d % 10 == 3 && d != 13 ? "rd" : "th";
        return "every month on the " + std::to_string(d) + th;
    }
    if (a.repeat == "yearly") {
        const personal::Date d = personal::dateOf(day);
        return ko ? "매년 " + std::to_string(d.month) + "월 " + std::to_string(d.day) + "일"
                  : std::string("every year on ") + kMonthEn[d.month - 1] + " " + std::to_string(d.day);
    }
    const uint8_t bits = a.days ? a.days : static_cast<uint8_t>(1u << personal::weekdayOf(day));
    if (bits == 0x41) return ko ? "주말마다" : "every weekend";
    std::vector<std::string> on;
    for (int i = 1; i <= 7; ++i) if (bits >> (i % 7) & 1) on.emplace_back(ko ? kWeekdayKo[i % 7] : kWeekdayEn[i % 7]);
    std::string out = ko ? "매주 " : "every ";
    for (size_t i = 0; i < on.size(); ++i) out += (i == 0 ? "" : ko ? ", " : i + 1 == on.size() ? " and " : ", ") + on[i];
    return out;
}

// "Remind me to call Mom at 5", "Remind me at 9 tomorrow to take my medicine",
// "Remind me in 20 minutes to check the oven", "Set a reminder for 5pm to call Mom";
// "5시에 엄마한테 전화하라고 알려 줘", "내일 아침 9시에 약 먹으라고 알려 줘", "30분 후에
// 오븐 확인하라고 알려 줘". No time: asked for one (date and time ""). A day with no
// hour: 9 in the morning ("tomorrow morning": its part). A time already gone today: tomorrow.
std::optional<QuickCommand> reminder(const std::string& question, const std::string& original, std::time_t now) {
    static const regex en_ask("^(?:remind me|set (?:a |an )?reminder|add (?:a |an )?reminder|create (?:a |an )?reminder|"
                              "make (?:a |an )?reminder|new reminder|reminder)(?: (.+))?$");
    static const regex ko_ask("^(.+?)(하라고|으라고|이라고|라고) ?(?:좀 )?(?:알려|말해|리마인드해|상기시켜) ?(?:줘|줘요|주세요|줄래|줄래요|줄 ?수 ?있어)$");
    static const regex ko_set("^(.+?) ?(?:리마인더|리마인드)(?:를|을)?(?: ?(?:설정|추가|등록|맞춰))?(?: ?해)?(?: ?(?:줘|줘요|주세요|줄래))?$");
    std::string body;
    bool ko = false;
    std::string ko_form;
    smatch m;
    if (std::regex_match(question, m, en_ask)) {
        body = m[1].str();
    } else if (std::regex_match(question, m, ko_ask)) {
        ko = true;
        body = m[1].str();
        ko_form = m[2].str();
    } else if (std::regex_match(question, m, ko_set)) {
        ko = true;
        body = m[1].str();
    } else {
        return std::nullopt;
    }

    struct tm lt{};
    localtime_r(&now, &lt);
    const int today = todayOf(now), minute_now = lt.tm_hour * 60 + lt.tm_min;
    int day = personal::kNoDay, at = -1;     // (minutes into the day)
    std::string en_when, ko_when;
    const auto say_day = [&](int d) {
        en_when = d == today ? "today" : d == today + 1 ? "tomorrow" : "on " + dateEn(d);
        ko_when = d == today ? "오늘" : d == today + 1 ? "내일" : dateKo(d);
    };
    const auto again = takeAgain(body);
    if (again) {
        const auto days = takeDays(body, today, false);
        const Days::Part part = days && days->part != Days::None ? days->part : again->part;
        auto time = takeTime(body, part);
        if (!time) time = partTime(body, part);
        at = time ? time->h * 60 + time->m : 9 * 60;
        day = days ? days->from : at > minute_now ? today : today + 1;
        if (again->days) while (!(again->days >> personal::weekdayOf(day) & 1)) ++day;
        const std::string clock_en = timeSaid(at / 60, at % 60, false), clock_ko = timeSaid(at / 60, at % 60, true);
        en_when = againSaid(*again, day, false) + " at " + clock_en;
        ko_when = againSaid(*again, day, true) + " " + clock_ko;
    } else if (const auto later = takeLater(body)) {
        if (*later < 1 || *later > 7 * 24 * 60) return std::nullopt;
        const std::time_t due = now + static_cast<std::time_t>(std::lround(*later * 60));
        struct tm d{};
        localtime_r(&due, &d);
        day = todayOf(due);
        at = d.tm_hour * 60 + d.tm_min;
        const long mins = std::lround(*later);
        const std::string clock_en = timeSaid(d.tm_hour, d.tm_min, false), clock_ko = timeSaid(d.tm_hour, d.tm_min, true);
        en_when = "in " + lengthOf(mins, false) + " (" + (day == today ? "" : day == today + 1 ? "tomorrow " : dateEn(day) + " ") + "at " + clock_en + ")";
        ko_when = lengthOf(mins, true) + " 후(" + (day == today ? "" : day == today + 1 ? "내일 " : dateKo(day) + " ") + clock_ko + ")";
    } else {
        const auto days = takeDays(body, today, false);
        auto time = takeTime(body, days ? days->part : Days::None);
        if (!time && days) time = partTime(body, days->part);
        if (days) day = days->from;
        if (time) at = time->h * 60 + time->m;
        if (day != personal::kNoDay && at >= 0) day = nightsDay(question, day, at, today, minute_now);
        if (day != personal::kNoDay && at < 0) at = 9 * 60;
        if (day == personal::kNoDay && at >= 0) day = at > minute_now ? today : today + 1;
        if (day != personal::kNoDay) {
            say_day(day);
            const std::string clock_en = timeSaid(at / 60, at % 60, false), clock_ko = timeSaid(at / 60, at % 60, true);
            en_when += " at " + clock_en;
            ko_when += " " + clock_ko;
        }
    }

    // What it's for: what's left, as written.
    static const regex en_lead("^(?:(?:for|about|to|that|of|on|at)(?: |$))+");
    static const regex en_tail("(?: (?:on|at|for|to|please))+$");
    static const regex ko_lead("^(?:에|에는) ");
    static const regex ko_tail(" ?(?:에|에는)$");
    std::string title = body;
    if (!ko) {
        title = std::regex_replace(title, en_lead, "");
        title = std::regex_replace(title, en_tail, "");
    } else {
        title = std::regex_replace(title, ko_lead, "");
        title = std::regex_replace(title, ko_tail, "");
    }
    tidy(title);
    if (ko && !ko_form.empty()) {   // "전화하라고" → "전화하기", "약 먹으라고" → "약 먹기", "약속이라고" → "약속"
        if (ko_form == "하라고") title += "하기";
        else if (ko_form == "으라고" || ko_form == "라고") title += "기";
    }
    static const regex not_mine("(?:^| )(?:alarm|timer|알람|타이머)(?= |$)");
    if (std::regex_search(title, not_mine)) return std::nullopt;
    if (title.size() > 70) return std::nullopt;
    if (!ko && !title.empty()) {
        title = asWritten(original, title);
        if (title[0] >= 'a' && title[0] <= 'z') title[0] = static_cast<char>(title[0] - 'a' + 'A');
    }
    if (title.empty()) return std::nullopt;   // ("remind me at 5": of what? the model asks)
    static const regex asked("^(?:what|when|where|who|how|why|if|whether|which)(?: |$)", std::regex::icase);
    if (!ko && std::regex_search(title, asked)) return std::nullopt;   // ("remind me what time it is")

    QuickCommand q;
    q.tool = "add_reminder";
    q.args.set("title", title);
    q.args.set("date", day == personal::kNoDay ? std::string() : personal::dayText(day));
    q.args.set("time", day == personal::kNoDay ? std::string() : hhmm(at / 60, at % 60));
    std::string on;
    if (again && again->repeat == "weekly") {
        static const char* kAbbr[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};
        const uint8_t bits = again->days ? again->days : static_cast<uint8_t>(1u << personal::weekdayOf(day));
        for (int i = 0; i < 7; ++i) if (bits >> i & 1) on += (on.empty() ? "" : " ") + std::string(kAbbr[i]);
    }
    q.args.set("repeat", again ? again->repeat : std::string());
    q.args.set("days", on);
    q.when_en = en_when;
    q.when_ko = ko_when;
    return q;
}

// "What are my reminders?", "리마인더 뭐 있어?"; "Cancel the milk reminder", "Cancel the
// reminder to call Mom", "우유 리마인더 취소해 줘", "엄마한테 전화하라는 알림 지워 줘".
std::optional<QuickCommand> reminderList(const std::string& s) {
    static const regex en("^(?:what are|show|list|read|tell|check)(?: me)?(?: all)? (?:my|the) reminders$|^(?:list|show) reminders$|"
                          "^(?:do i have|have i got|are there|have i set|did i set) any reminders(?: set)?$|^what reminders (?:do i have|have i set|are there)$|"
                          "^(?:my|all my) reminders$");
    static const regex ko("^(?:(?:내|제) )?(?:리마인더|알림 ?예약)(?: ?목록)?(?:이|은|는|을|를)? ?(?:뭐 ?있어|뭐 ?있어요|뭐 ?있지|뭐야|있어|있어요|"
                          "보여 ?줘|보여 ?주세요|알려 ?줘|알려 ?주세요|확인해 ?줘)?$");
    if (!std::regex_match(s, en) && !std::regex_match(s, ko)) return std::nullopt;
    QuickCommand q;
    q.tool = "list_reminders";
    return q;
}

std::optional<QuickCommand> reminderCancel(const std::string& s) {
    static const regex en1("^(?:cancel|delete|remove|clear|drop|stop|turn off)(?: the| my)? reminders? (?:to|about|for|of) (.+)$");
    static const regex en2("^(?:cancel|delete|remove|clear|drop|stop|turn off)(?: the| my)? (.+?) reminders?$");
    static const regex en3("^stop reminding me (?:to|about|of) (.+)$");
    static const regex ko("^(.+?) ?(리마인더|알림)(?:은|는|을|를|들|들을)? ?(?:다 |모두 |전부 )?(취소|삭제|지워|없애|그만|꺼)(?:해)? ?(?:줘|줘요|주세요|줄래)?$");
    smatch m;
    bool or_notices = false;
    if (std::regex_match(s, m, ko)) {
        or_notices = m[2].str() == "알림" && (m[3].str() == "삭제" || m[3].str() == "지워" || m[3].str() == "없애");
    } else if (!std::regex_match(s, m, en1) && !std::regex_match(s, m, en2) && !std::regex_match(s, m, en3)) {
        return std::nullopt;
    }
    std::string about = m[1].str();
    static const regex ko_said("(?:하라는|으라는|라는|하라고 한|라고 한)$");
    about = std::regex_replace(about, ko_said, "");
    tidy(about);
    static const regex not_one("^(?:all|every|all the|all my|모든|전부|다)$");
    if (about.empty() || std::regex_match(about, not_one)) return std::nullopt;
    QuickCommand q;
    q.tool = "cancel_reminder";
    q.args.set("about", about);
    q.or_notices = or_notices;
    return q;
}

// ── Notifications ──
// "What did I miss?", "any notifications?"; "뭐 놓쳤어?", "알림 뭐 왔어?". Read here and
// answered here: what others wrote to the person goes to no model.
std::optional<QuickCommand> noticeList(const std::string& s) {
    static const regex en("^(?:what did i miss|did i miss anything|have i missed anything|what have i missed|what's new|anything new|"
                          "any (?:new )?notifications|(?:do i have|are there|have i got|did i get) any (?:new )?notifications|"
                          "what are my notifications|what notifications do i have|(?:read|show|tell|check)(?: me)? (?:my|the)(?: new)? notifications|"
                          "(?:my|new) notifications)$");
    static const regex ko("^(?:(?:내가|제가) )?(?:뭐|뭘|무엇을) 놓쳤(?:어|어요|지|나|나요|을까)$|^놓친 (?:거|것|알림)(?: ?있어| ?있어요| ?있나| ?뭐야| ?뭐 ?있어)?$|"
                          "^(?:새 )?알림(?:이|은)? ?(?:뭐 ?왔어|뭐 ?왔어요|왔어|왔어요|있어|있어요|뭐 ?있어|뭐 ?있어요|뭐야)$|"
                          "^(?:새 )?알림(?:을|들)? ?(?:읽어|보여|알려) ?(?:줘|주세요)$");
    if (!std::regex_match(s, en) && !std::regex_match(s, ko)) return std::nullopt;
    QuickCommand q;
    q.tool = "list_notifications";
    return q;
}

// "Clear the Mail notifications", "dismiss notifications from Calendar"; "메일에서 온 알림
// 지워 줘", "알림 다 지워 줘" (which app's? all of everyone's at once can't be).
std::optional<QuickCommand> noticeClear(const std::string& s) {
    static const regex en("^(?:clear|dismiss|delete|remove)(?: all)?(?: of)?(?: the| my)?(?: (.+?))? notifications?(?: from (.+))?$");
    static const regex ko_from("^(.+?)(?:에서|한테서|로부터) 온 알림(?:을|들을|들)? ?(?:다 |모두 |전부 )?(?:지워|삭제해|없애) ?(?:줘|줘요|주세요|줄래)?$");
    static const regex ko_all("^(?:모든 |전체 )?알림(?:을|들을|들)? ?(?:다 |모두 |전부 )?(?:지워|삭제해|없애) ?(?:줘|줘요|주세요|줄래)?$");
    smatch m;
    std::string app;
    if (std::regex_match(s, m, en)) {
        app = m[2].matched ? m[2].str() : m[1].str();
        if (app.find("reminder") != std::string::npos) return std::nullopt;
    } else if (std::regex_match(s, m, ko_from)) {
        app = m[1].str();
    } else if (!std::regex_match(s, ko_all)) {
        return std::nullopt;
    }
    tidy(app);
    static const regex every("^(?:all|every|all the|all my|new|old|those|these|them)$");
    if (std::regex_match(app, every)) app.clear();
    QuickCommand q;
    q.tool = "clear_notifications";
    q.args.set("app", app);
    q.args.set("id", 0);
    return q;
}

// "Skip tomorrow's trash reminder", "Skip the medicine reminder today"; "내일 쓰레기 알림
// 건너뛰어 줘", "약 알림 오늘은 쉬어 줘". No day: its next one.
std::optional<QuickCommand> reminderSkip(const std::string& s, int today) {
    static const regex en("^skip(?: just)? (?:the |my )?(?:(today|tomorrow|next)(?:'s)? )?(.+?) reminder(?: (?:for )?(today|tomorrow|this time|this once|just this once|once))?$");
    static const regex ko("^(?:(오늘|내일|이번)(?:은|에는|만)? )?(.+?) ?(?:리마인더|알림)(?:은|는|을|를)? (?:(오늘|내일|이번에?|이번만|한 ?번만?)(?:은|는)? )?"
                          "(?:건너뛰어|쉬어|빼) ?(?:줘|줘요|주세요|줄래)?$");
    smatch m;
    if (!std::regex_match(s, m, en) && !std::regex_match(s, m, ko)) return std::nullopt;
    std::string about = m[2].str();
    const std::string when = m[1].matched ? m[1].str() : m[3].str();
    static const regex ko_said("(?:하라는|으라는|라는|하라고 한|라고 한)$");
    about = std::regex_replace(about, ko_said, "");
    tidy(about);
    if (about.empty()) return std::nullopt;
    QuickCommand q;
    q.tool = "skip_reminder";
    q.args.set("about", about);
    q.args.set("date", when == "today" || when == "오늘" ? personal::dayText(today)
                       : when == "tomorrow" || when == "내일" ? personal::dayText(today + 1) : std::string());
    return q;
}

// "Snooze that for 10 minutes", "Snooze the milk reminder", "Remind me again in 5
// minutes"; "10분 뒤에 다시 알려 줘", "우유 알림 30분 미뤄 줘". No words: the one that
// just went off. No time: 10 minutes.
std::optional<QuickCommand> reminderSnooze(const std::string& s) {
    static const regex en_snooze("^snooze(?: it| that| this| the reminder| (?:the |my )?(.+?) reminder)?(?: (?:for|by) (.+))?$");
    static const regex en_again("^remind me (?:again|later)(?: in (.+))?$");
    static const regex ko("^(?:(.+?) ?(?:리마인더|알림)(?:은|는|을|를)? )?(?:(\\d+ ?시간(?: ?반| ?\\d+ ?분)?|\\d+ ?분|반 ?시간) ?(?:후에?|뒤에?|있다가|이따가?|더)? ?)?"
                          "(?:다시 알려|다시 말해|미뤄|연기해|스누즈해) ?(?:줘|줘요|주세요|줄래)$");
    smatch m;
    std::string about, length;
    if (std::regex_match(s, m, en_snooze) || std::regex_match(s, m, ko)) {
        about = m[1].str();
        length = m[2].str();
    } else if (std::regex_match(s, m, en_again)) {
        length = m[1].str();
    } else {
        return std::nullopt;
    }
    static const regex just("^(?:그|이|저|방금|아까|방금 그|아까 그|that|this|it)$");
    if (std::regex_match(about, just)) about.clear();
    double minutes = 10;
    if (!length.empty()) {
        if (length == "반 시간" || length == "반시간") length = "30분";
        std::optional<double> v = minutesIn(length);
        if (!v) {
            static const regex sp(" ");
            v = minutesIn(std::regex_replace(length, sp, ""));
        }
        if (!v || *v < 1 || *v > 24 * 60) return std::nullopt;
        minutes = std::round(*v);
    }
    QuickCommand q;
    q.tool = "snooze_reminder";
    q.args.set("about", about);
    q.args.set("minutes", minutes);
    return q;
}

// "Move the milk reminder to 5 pm", "Move my reminder to call Mom to tomorrow at 9";
// "우유 알림 내일 오후 3시로 옮겨 줘". A day with no time keeps its time; a time with no
// day keeps its day.
std::optional<QuickCommand> reminderMove(const std::string& s, int today, int minute_now) {
    static const regex en1("^(?:move|change|push|reschedule|put)(?: the| my)? (.+?) reminder (?:to|till|until|for) (.+)$");
    static const regex en2("^(?:move|change|push|reschedule|put)(?: the| my)? reminder (?:about|for|to) (.+?) (?:to|till|until) (.+)$");
    static const regex ko("^(.+?) ?(?:리마인더|알림)(?:은|는|을|를)? (.+?)(?:으로|로) ?(?:옮겨|바꿔|변경해|미뤄|당겨) ?(?:줘|줘요|주세요|줄래)?$");
    smatch m;
    if (!std::regex_match(s, m, en2) && !std::regex_match(s, m, en1) && !std::regex_match(s, m, ko)) return std::nullopt;   // (en2 first: "the reminder to call Mom to 5")
    std::string about = m[1].str(), when = m[2].str();
    static const regex ko_said("(?:하라는|으라는|라는|하라고 한|라고 한)$");
    about = std::regex_replace(about, ko_said, "");
    tidy(about);
    if (about.empty()) return std::nullopt;
    const std::string said = when;
    auto days = takeDays(when, today, false);
    auto time = takeTime(when, days ? days->part : Days::None);
    if (!time && days) time = partTime(when, days->part);
    if (!days && !time) return std::nullopt;
    if (days && time) days = oneDay(nightsDay(said, days->from, time->h * 60 + time->m, today, minute_now), today, days->part);
    tidy(when);
    if (!when.empty()) return std::nullopt;   // (something else was said: the model reads it)
    QuickCommand q;
    q.tool = "move_reminder";
    q.args.set("about", about);
    q.args.set("date", days ? personal::dayText(days->from) : std::string());
    q.args.set("time", time ? hhmm(time->h, time->m) : std::string());
    q.args.set("just_next", days.has_value());   // (of one that repeats: a day said is that one day)
    return q;
}

// "today at 5 PM", "tomorrow at 9 AM", "on Friday, December 25 at 8 AM"; "오늘 오후 5시".
std::string reminderWhen(const std::string& line, bool ko) {
    const int day = personal::dayFrom(line.substr(0, 10)), today = todayOf(std::time(nullptr));
    const int h = std::stoi(line.substr(11, 2)), m = std::stoi(line.substr(14, 2));
    if (ko) return (day == today ? std::string("오늘") : day == today + 1 ? std::string("내일") : dateKo(day)) + " " + timeSaid(h, m, true);
    return (day == today ? std::string("today") : day == today + 1 ? std::string("tomorrow") : "on " + dateEn(day)) + " at " + timeSaid(h, m, false);
}

// ── sums and units ───────────────────────────────────────────────────────────
// "15% of 80", "12 * 7.5", "5 miles in km"; "80의 15%", "섭씨 30도는 화씨로?": worked out
// here. A model does arithmetic by guessing, and a small one guesses wrong. Only a whole
// question that is one sum or one conversion; anything more is the model's.
namespace {

// A number as it is said back: whole if it is, else ten digits at most.
std::string numberSaid(double v) {
    char b[48];
    if (std::fabs(v) < 1e15 && v == std::round(v)) std::snprintf(b, sizeof b, "%.0f", v);
    else std::snprintf(b, sizeof b, "%.10g", v);
    return b[0] == '-' && std::string(b).find_first_not_of("-0.") == std::string::npos ? "0" : b;
}

// A converted amount: three decimals (one from 100 up), nothing kept that says nothing.
std::string amountSaid(double v) {
    char b[48];
    const double a = std::fabs(v);
    if (a != 0 && a < 0.001) std::snprintf(b, sizeof b, "%.3g", v);
    else std::snprintf(b, sizeof b, a >= 100 ? "%.1f" : "%.3f", v);
    std::string s = b;
    if (s.find('.') != std::string::npos && s.find('e') == std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

// The sum itself: + - * / ^, brackets, a minus before a number. `problem` says why not.
struct Sum {
    const std::string& s;
    size_t at = 0;
    std::string problem;   // "divide_by_zero", "too_long"
    bool bad = false;      // not a sum at all
    int binary = 0, depth = 0;

    void space() { while (at < s.size() && s[at] == ' ') ++at; }
    double number() {
        const size_t from = at;
        int digits = 0;
        while (at < s.size() && (std::isdigit(static_cast<unsigned char>(s[at])) || s[at] == '.')) digits += s[at] != '.', ++at;
        const std::string text = s.substr(from, at - from);
        if (!digits || std::count(text.begin(), text.end(), '.') > 1) return bad = true, 0;
        if (digits > 15 && problem.empty()) problem = "too_long";
        return std::strtod(text.c_str(), nullptr);
    }
    double atom() {
        space();
        if (at >= s.size() || ++depth > 40) return bad = true, 0;
        double v = 0;
        if (s[at] == '(') {
            ++at;
            v = sum();
            space();
            if (at >= s.size() || s[at] != ')') return bad = true, 0;
            ++at;
        } else if (s[at] == '-') {
            ++at;
            v = -power();   // (-2^2 is -4)
        } else {
            v = number();
        }
        --depth;
        return v;
    }
    double power() {
        const double base = atom();
        space();
        if (bad || at >= s.size() || s[at] != '^') return base;
        ++at, ++binary;
        return std::pow(base, power());   // (2^3^2 is 2^9; a minus before the power is atom's)
    }
    double product() {
        double v = power();
        for (space(); !bad && at < s.size() && (s[at] == '*' || s[at] == '/'); space()) {
            const char op = s[at++];
            ++binary;
            const double r = power();
            if (op == '*') v *= r;
            else if (r == 0) { if (problem.empty()) problem = "divide_by_zero"; }
            else v /= r;
        }
        return v;
    }
    double sum() {
        double v = product();
        for (space(); !bad && at < s.size() && (s[at] == '+' || s[at] == '-'); space()) {
            const char op = s[at++];
            ++binary;
            const double r = product();
            v = op == '+' ? v + r : v - r;
        }
        return v;
    }
};

void replaceAll(std::string& s, const std::string& what, const std::string& with) {
    for (size_t i = s.find(what); i != std::string::npos; i = s.find(what, i + with.size())) s.replace(i, what.size(), with);
}

// The question as a sum is read: lower case, no "what is" before it or "=" after it, the
// words for the signs as signs, "1,000" as 1000. `asked`: it was asked for as a sum.
std::string sumText(const std::string& question, bool& asked) {
    std::string s;
    for (char c : question) s += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c == '\t' || c == '\n' ? ' ' : c;
    replaceAll(s, "×", "*"), replaceAll(s, "÷", "/"), replaceAll(s, "−", "-"), replaceAll(s, "–", "-");
    const auto trim = [&s] {
        while (!s.empty() && std::string(" .!?~").find(s.back()) != std::string::npos) s.pop_back();
        while (!s.empty() && s.front() == ' ') s.erase(0, 1);
    };
    trim();
    static const regex lead("^(?:hey |ok |okay |please |can you |could you )*(?:what is|what's|whats|calculate|compute|work out|how much is) ");
    static const regex tail("(?: ?=| equals| is what| please)$");
    static const regex ko_tail("(?:은|는|이|가)? ?(?:얼마야|얼마예요|얼마에요|얼마인가요|얼마지|얼마|뭐야|몇이야|계산해 ?줘|계산해 ?주세요|계산 ?좀 ?해 ?줘|계산)$");
    static const regex ko_particle("(\\d|\\))(?:은|는)$");
    std::string t = std::regex_replace(s, lead, "");
    asked = t != s;
    s = t;
    for (const regex* r : {&tail, &ko_tail}) {
        t = std::regex_replace(s, *r, "");
        asked = asked || t != s;
        s = t;
        trim();
    }
    s = std::regex_replace(s, ko_particle, "$1");
    for (const auto& [word, sign] : {std::pair<const char*, const char*>{" plus ", "+"}, {" minus ", "-"}, {" times ", "*"}, {" multiplied by ", "*"},
                                     {" divided by ", "/"}, {" over ", "/"}, {" to the power of ", "^"}, {" 더하기 ", "+"}, {" 빼기 ", "-"},
                                     {" 곱하기 ", "*"}, {" 나누기 ", "/"}})
        if (s.find(word) != std::string::npos) asked = true, replaceAll(s, word, sign);   // ("100 divided by 8" isn't a date)
    static const regex by("(\\d) ?x ?(\\d)");   // 3 x 4
    static const regex thousands("(\\d),(\\d{3})(?!\\d)");
    s = std::regex_replace(s, by, "$1*$2");
    for (int i = 0; i < 6; ++i) s = std::regex_replace(s, thousands, "$1$2");
    return s;
}

std::optional<QuickCommand> sums(const std::string& question) {
    if (question.size() > 120) return std::nullopt;
    bool asked = false;
    const std::string s = sumText(question, asked);
    QuickCommand q;
    q.tool = "calculate";
    const auto answer = [&q](double v, const std::string& problem) -> std::optional<QuickCommand> {
        if (!problem.empty()) q.args.set("problem", problem);
        else if (!std::isfinite(v) || std::fabs(v) >= 1e15) q.args.set("problem", "too_large");
        else q.args.set("answer", numberSaid(v));
        return q;
    };
    const auto one = [](const std::string& text, std::string& problem) {
        if (std::count_if(text.begin(), text.end(), [](char c) { return c != '.'; }) > 15) problem = "too_long";
        return std::strtod(text.c_str(), nullptr);
    };
    // A part of a number: "15% of 80", "80의 15%".
    static const regex num_only("^\\d+(?:\\.\\d+)?$");
    static const regex en_pct("^(\\d+(?:\\.\\d+)?) ?(?:%|percent|per cent) of (\\d+(?:\\.\\d+)?)$");
    static const regex ko_pct("^(\\d+(?:\\.\\d+)?)의 (\\d+(?:\\.\\d+)?) ?(?:%|퍼센트|프로)$");
    smatch m;
    if (std::regex_match(s, m, en_pct) || std::regex_match(s, m, ko_pct)) {
        const bool ko = m.format("$0").find("의") != std::string::npos;
        std::string problem;
        const double pct = one(m[ko ? 2 : 1].str(), problem), of = one(m[ko ? 1 : 2].str(), problem);
        return answer(of * pct / 100, problem);
    }
    if (s.empty() || s.find_first_not_of("0123456789.+-*/^() ") != std::string::npos) return std::nullopt;
    // "12/25", "2026-12-27", "010-1234-5678": a date or a number of somebody's, unless it
    // was asked for as a sum.
    static const regex dateish("^\\d+(?:[-/.]\\d+){1,3}$");
    if (!asked && std::regex_match(s, dateish)) return std::nullopt;
    Sum sum{s};
    const double v = sum.sum();
    sum.space();
    if (sum.bad || sum.at != s.size() || !sum.binary) return std::nullopt;
    return answer(v, sum.problem);
}

// Units, each in its kind's own measure: a metre, a gram, a litre, a metre a second. (A
// degree is worked out apart.)
struct Unit {
    const char* key;
    int kind;          // 0 length, 1 weight, 2 volume, 3 speed, 4 warmth
    double in_base;
    const char* one;   // as said back in English: one, and more than one
    const char* many;
    const char* ko;    // and in Korean, with its 은 or 는
    const char* ko_topic;
    const char* names; // as asked, a | between them
};
const Unit kUnits[] = {
    {"mm", 0, 0.001, "mm", "mm", "밀리미터", "는", "mm|millimeter|millimeters|millimetre|millimetres|밀리미터|밀리"},
    {"cm", 0, 0.01, "cm", "cm", "센티미터", "는", "cm|centimeter|centimeters|centimetre|centimetres|센티미터|센치미터|센티|센치"},
    {"m", 0, 1, "m", "m", "미터", "는", "m|meter|meters|metre|metres|미터"},
    {"km", 0, 1000, "km", "km", "킬로미터", "는", "km|kilometer|kilometers|kilometre|kilometres|킬로미터|키로미터"},
    {"inch", 0, 0.0254, "inch", "inches", "인치", "는", "in|inch|inches|인치"},
    {"foot", 0, 0.3048, "foot", "feet", "피트", "는", "ft|foot|feet|피트"},
    {"yard", 0, 0.9144, "yard", "yards", "야드", "는", "yd|yard|yards|야드"},
    {"mile", 0, 1609.344, "mile", "miles", "마일", "은", "mi|mile|miles|마일"},
    {"g", 1, 1, "g", "g", "그램", "은", "g|gram|grams|그램"},
    {"kg", 1, 1000, "kg", "kg", "킬로그램", "은", "kg|kilo|kilos|kilogram|kilograms|킬로그램|키로그램"},
    {"ounce", 1, 28.349523125, "ounce", "ounces", "온스", "는", "oz|ounce|ounces|온스"},
    {"pound", 1, 453.59237, "pound", "pounds", "파운드", "는", "lb|lbs|pound|pounds|파운드"},
    {"ml", 2, 0.001, "ml", "ml", "밀리리터", "는", "ml|milliliter|milliliters|millilitre|millilitres|밀리리터"},
    {"l", 2, 1, "litre", "litres", "리터", "는", "l|liter|liters|litre|litres|리터"},
    {"gallon", 2, 3.785411784, "US gallon", "US gallons", "갤런", "은", "gal|gallon|gallons|갤런"},
    {"km/h", 3, 1 / 3.6, "km/h", "km/h", "km/h", "는", "km/h|kph|kmh|kilometers per hour|kilometres per hour|kilometers an hour|kilometres an hour"},
    {"mph", 3, 0.44704, "mph", "mph", "mph", "는", "mph|miles per hour|miles an hour"},
    {"m/s", 3, 1, "m/s", "m/s", "m/s", "는", "m/s|meters per second|metres per second"},
    {"c", 4, 0, "°C", "°C", "섭씨", "", "c|°c|celsius|centigrade|degrees celsius|degree celsius|degrees c|degrees centigrade|섭씨"},
    {"f", 4, 0, "°F", "°F", "화씨", "", "f|°f|fahrenheit|degrees fahrenheit|degree fahrenheit|degrees f|화씨"},
};

const Unit* unitNamed(const std::string& name) {
    for (const Unit& u : kUnits) {
        const std::string names = std::string("|") + u.names + "|";
        if (names.find("|" + name + "|") != std::string::npos) return &u;
    }
    return nullptr;
}
const Unit* unitKeyed(const std::string& key) {
    for (const Unit& u : kUnits)
        if (key == u.key) return &u;
    return nullptr;
}

// Every name of a unit, the longest first (so "킬로미터" isn't read as "미터" after "킬로").
const std::string& unitNames() {
    static const std::string all = [] {
        std::vector<std::string> names;
        for (const Unit& u : kUnits) {
            std::string n;
            for (const char* p = u.names;; ++p) {
                if (*p && *p != '|') { n += *p; continue; }
                names.push_back(n), n.clear();
                if (!*p) break;
            }
        }
        std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return a.size() != b.size() ? a.size() > b.size() : a < b; });
        std::string out;
        for (const std::string& n : names) out += (out.empty() ? "" : "|") + n;
        return out;
    }();
    return all;
}

std::optional<QuickCommand> units(const std::string& question) {
    if (question.size() > 120) return std::nullopt;
    std::string s;
    for (char c : question) s += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c == '\t' || c == '\n' ? ' ' : c;
    replaceAll(s, "−", "-");
    while (!s.empty() && std::string(" .!?~").find(s.back()) != std::string::npos) s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(0, 1);
    static const regex thousands("(\\d),(\\d{3})(?!\\d)");
    for (int i = 0; i < 6; ++i) s = std::regex_replace(s, thousands, "$1$2");
    const std::string num = "(-?\\d+(?:\\.\\d+)?)", unit = "(" + unitNames() + ")";
    static const regex en1("^(?:convert |what is |what's |whats |how much is )?" + num + " ?" + unit + " (?:in|to|into|as) " + unit + "$");
    static const regex en2("^how many " + unit + " (?:is|are|in|are in|is in|are there in) " + num + " ?" + unit + "$");
    static const std::string ko_end = "(?: ?(?:이야|야|예요|이에요|인가요|일까|일까요|이지|지|바꿔 ?줘|변환해 ?줘|환산해 ?줘|바꾸면|얼마야|얼마예요|얼마|알려 ?줘))?";
    static const regex ko1("^" + num + " ?" + unit + "(?:은|는|를|을|이|가)? ?(?:몇 ?)?" + unit + "(?:로|으로)?" + ko_end + "$");
    static const regex ko_deg("^(섭씨|화씨) ?" + num + " ?도(?:는|를|은|면)? ?(섭씨|화씨)(?:로|으로)?(?: ?몇 ?도)?(?: ?(?:바꾸면|바꿔 ?줘|변환해 ?줘))?" + ko_end + "$");
    smatch m;
    std::string amount, from, to;
    if (std::regex_match(s, m, en1) || std::regex_match(s, m, ko1)) amount = m[1], from = m[2], to = m[3];
    else if (std::regex_match(s, m, en2)) to = m[1], amount = m[2], from = m[3];
    else if (std::regex_match(s, m, ko_deg)) from = m[1], amount = m[2], to = m[3];
    else return std::nullopt;
    const Unit* a = unitNamed(from);
    const Unit* b = unitNamed(to);
    if (!a || !b || a->kind != b->kind || a == b) return std::nullopt;   // ("5 miles in kg" is the model's to answer)
    QuickCommand q;
    q.tool = "convert_units";
    q.args.set("amount", amount);
    q.args.set("from", a->key);
    q.args.set("to", b->key);
    if (std::count_if(amount.begin(), amount.end(), [](char c) { return c >= '0' && c <= '9'; }) > 15) {
        q.args.set("problem", "too_long");
        return q;
    }
    const double v = std::strtod(amount.c_str(), nullptr);
    double r = 0;
    if (a->kind == 4) r = a->key[0] == 'c' ? v * 9 / 5 + 32 : (v - 32) * 5 / 9;
    else r = v * a->in_base / b->in_base;
    if (!std::isfinite(r) || std::fabs(r) >= 1e15) q.args.set("problem", "too_large");
    else q.args.set("answer", amountSaid(r));
    return q;
}

std::string sumSaid(const QuickCommand& q, bool ko) {
    const Json& a = q.args;
    const std::string& problem = a["problem"].str();
    if (problem == "divide_by_zero") return ko ? "0으로는 나눌 수 없어요." : "You can't divide by zero.";
    if (problem == "too_long") return ko ? "숫자가 너무 길어서 정확히 계산할 수 없어요." : "That number is too long for me to work out exactly.";
    if (problem == "too_large") return ko ? "결과가 너무 커서 계산할 수 없어요." : "The result is too large for me to work out.";
    const std::string& answer = a["answer"].str();
    if (q.tool == "calculate") return ko ? answer + "입니다." : "It's " + answer + ".";
    const Unit* from = unitKeyed(a["from"].str());
    const Unit* to = unitKeyed(a["to"].str());
    if (!from || !to) return answer;
    const std::string& amount = a["amount"].str();
    if (from->kind == 4) {
        if (ko) return std::string(from->ko) + " " + amount + "도는 " + to->ko + " " + answer + "도입니다.";
        return amount + from->one + " is " + answer + to->one + ".";
    }
    if (ko) {
        const bool word = static_cast<unsigned char>(from->ko[0]) >= 0x80;   // (after "km/h" a space reads better)
        return amount + (word ? "" : " ") + from->ko + from->ko_topic + " " + answer + (word ? "" : " ") + to->ko + "입니다.";
    }
    const auto named = [](const std::string& n, const Unit* u) { return n + " " + (n == "1" ? u->one : u->many); };
    return named(amount, from) + " is " + named(answer, to) + ".";
}

}  // namespace

std::optional<QuickCommand> quickCommand(const std::string& question, std::time_t now) {
    const std::string s = normal(question);
    if (s.empty() || s.size() > 320) return std::nullopt;
    if (auto q = memoryCommand(s, question)) return q;
    if (s.size() > 120) return std::nullopt;
    if (auto q = sums(question)) return q;
    if (auto q = units(question)) return q;
    if (auto q = timer(s)) return q;
    if (auto q = alarm(s)) return q;
    if (auto q = sound(s)) return q;
    if (auto q = music(s)) return q;
    if (auto q = setting(s)) return q;
    if (auto q = weather(s)) return q;
    const int today = todayOf(now);
    struct tm lt{};
    localtime_r(&now, &lt);
    const int minute_now = lt.tm_hour * 60 + lt.tm_min;
    if (auto q = morning(s)) return q;
    if (auto q = calendarLook(s, today)) return q;
    if (auto q = calendarAdd(s, question, today, minute_now)) return q;
    if (auto q = reminderList(s)) return q;
    if (auto q = noticeList(s)) return q;
    if (auto q = noticeClear(s)) return q;
    if (auto q = reminderSkip(s, today)) return q;
    if (auto q = reminderCancel(s)) return q;
    if (auto q = reminderSnooze(s)) return q;
    if (auto q = reminderMove(s, today, minute_now)) return q;
    if (auto q = reminder(s, question, now)) return q;
    return std::nullopt;
}

bool endsConversation(const std::string& said) {
    const std::string s = normal(said);
    if (s.empty() || s.size() > 60) return false;
    static const regex en(
        "^(?:(?:no|nope|ok|okay|great|good|alright|all right|cool|perfect|yes|yeah)(?:,? ))*"
        "(?:that's all|that is all|that's it|that'll be all|that's everything|thanks|thank you|thanks a lot|"
        "thank you very much|thank you so much|nothing|nothing else|never mind|nevermind|stop|stop listening|"
        "goodbye|good bye|bye|bye bye|i'm done|i'm good|i'm fine|we're done|all done|done|ok|okay|got it)"
        "(?:,? (?:thanks|thank you|bye))?$");
    static const regex ko(
        "^(?:(?:아니|아니요|아뇨|응|네|예|좋아|오케이)(?:,? ))*"
        "(?:이제 )?(?:됐어|됐어요|됐다|됐습니다|그만|그만해|그만해요|그만해 ?줘|고마워|고마워요|고맙습니다|"
        "감사해요|감사합니다|괜찮아|괜찮아요|없어|없어요|없습니다|끝|끝내|끝내 ?줘|끝났어|알았어|알았어요|알겠어|"
        "알겠어요|알겠습니다)"
        "(?:,? (?:고마워|고마워요|감사합니다))?$");
    return std::regex_match(s, en) || std::regex_match(s, ko);
}

ToolOutput runQuick(const QuickCommand& q) {
    if (q.tool == "calculate" || q.tool == "convert_units") return {q.args["answer"].str()};   // (worked out already)
    if (q.tool == "set_volume" && q.volume_by) {
        const ToolOutput now = runTool("get_volume", Json::object());
        if (now.error) return now;
        static const regex pct("(\\d+)%");
        smatch m;
        if (!std::regex_search(now.text, m, pct)) return {"The volume couldn't be read.", true};
        const int level = std::clamp(std::stoi(m[1].str()) + q.volume_by, 0, 100);
        Json args = Json::object();
        args.set("level", level);
        return runTool("set_volume", args);
    }
    if (q.tool == "morning_summary") {   // the parts morningSaid reads, a \x1f between them
        const std::time_t now = std::time(nullptr);
        struct tm lt{};
        localtime_r(&now, &lt);
        const int today = todayOf(now);
        Json day = Json::object();
        day.set("from_date", personal::dayText(today));
        day.set("to_date", personal::dayText(today));
        std::string packed = "morning\x1f" + std::to_string(today) + "\x1f" + std::to_string(lt.tm_hour);
        for (const auto& [tool, args] : {std::pair<const char*, Json>{"get_weather", Json::object()}, {"list_calendar_events", day},
                                         {"list_notifications", Json::object()}}) {
            const ToolOutput part = runTool(tool, args);
            std::string text = part.text;
            std::erase(text, '\x1f');
            packed += std::string("\x1f") + (part.error ? "!" : "+") + text;
        }
        return {packed};
    }
    if (q.tool == "cancel_reminder" && q.or_notices) {
        const ToolOutput r = runTool(q.tool, q.args, true);
        if (r.error || r.text != "none") return r;
        Json args = Json::object();
        args.set("app", q.args["about"].str());
        args.set("id", 0);
        ToolOutput n = runTool("clear_notifications", args);
        n.text = "notices:" + n.text;
        return n;
    }
    return runTool(q.tool, q.args, true);   // (their own words: a reminder they cancel isn't asked about)
}

namespace {

// "3 minutes ago", "3분 전".
std::string agoSaid(long minutes, bool ko) {
    if (minutes < 1) return ko ? "방금" : "just now";
    if (minutes < 60) return ko ? std::to_string(minutes) + "분 전" : std::to_string(minutes) + (minutes == 1 ? " minute ago" : " minutes ago");
    const long hours = minutes / 60;
    if (hours < 24) return ko ? std::to_string(hours) + "시간 전" : std::to_string(hours) + (hours == 1 ? " hour ago" : " hours ago");
    const long days = hours / 24;
    if (days == 1) return ko ? "어제" : "yesterday";
    return ko ? std::to_string(days) + "일 전" : std::to_string(days) + " days ago";
}

// list_notifications' lines: id, app, new or seen, minutes ago, title, message.
struct NoticeLine { std::string app, title; bool fresh; long minutes; };
std::vector<NoticeLine> noticeLines(const std::string& text) {
    std::vector<NoticeLine> out;
    for (size_t at = text.find('\n'); at != std::string::npos && at < text.size();) {
        size_t nl = text.find('\n', at + 1);
        const std::string line = text.substr(at + 1, nl == std::string::npos ? std::string::npos : nl - at - 1);
        at = nl;
        std::vector<std::string> f;
        for (size_t a = 0;;) {
            const size_t t = line.find('\t', a);
            f.push_back(line.substr(a, t == std::string::npos ? std::string::npos : t - a));
            if (t == std::string::npos) break;
            a = t + 1;
        }
        if (f.size() < 6) continue;
        long minutes = 0;
        try { minutes = std::stol(f[3]); } catch (...) {}
        out.push_back({f[1], f[4].empty() ? f[5] : f[4], f[2] == "new", minutes});
    }
    return out;
}

// "What did I miss?" said back: the new ones by app, newest app first; else the latest.
std::string noticesSaid(const std::string& text, bool ko) {
    const auto all = noticeLines(text);
    if (all.empty()) return ko ? "알림이 없어요." : "You don't have any notifications.";
    const auto quoted = [](const std::string& t) { return "\u201c" + t + "\u201d"; };
    const auto appSaid = [ko](const std::string& a) { return ko ? fbx::xkit::tr(a) : a; };
    std::vector<std::string> apps;   // newest first
    std::map<std::string, std::vector<const NoticeLine*>> fresh;
    for (const NoticeLine& n : all) {
        if (!n.fresh) continue;
        if (!fresh.contains(n.app)) apps.push_back(n.app);
        fresh[n.app].push_back(&n);
    }
    if (apps.empty()) {
        const NoticeLine& n = all.front();
        const std::string total = std::to_string(all.size());
        if (ko) return "새 알림은 없어요. 가장 최근 것은 " + appSaid(n.app) + "의 " + quoted(n.title) + "(" + agoSaid(n.minutes, true) + ")이고, 모두 " + total + "개예요.";
        return "Nothing new. The latest is from " + n.app + ": " + quoted(n.title) + ", " + agoSaid(n.minutes, false) +
               (all.size() == 1 ? "." : ". You have " + total + " in all.");
    }
    size_t count = 0;
    for (const auto& [a, l] : fresh) count += l.size();
    std::string said;
    size_t told_apps = 0, told = 0;
    for (const std::string& a : apps) {
        if (++told_apps > 3) break;
        const auto& l = fresh[a];
        std::string titles;
        for (size_t i = 0; i < l.size() && i < 2; ++i) titles += (i ? ", " : "") + quoted(l[i]->title);
        if (l.size() > 2) titles += ko ? " 외 " + std::to_string(l.size() - 2) + "개" : " and " + std::to_string(l.size() - 2) + " more";
        if (ko) said += " " + appSaid(a) + (l.size() > 1 ? " " + std::to_string(l.size()) + "개" : "") + ": " + titles + ".";
        else said += " " + a + (l.size() > 1 ? " (" + std::to_string(l.size()) + ")" : "") + ": " + titles + ".";
        told += l.size();
    }
    if (apps.size() > 3) {
        const std::string more = std::to_string(count - told), others = std::to_string(apps.size() - 3);
        said += ko ? " 그 밖에 다른 앱 " + others + "곳에서 " + more + "개가 더 있어요."
                   : " And " + more + " more from " + others + (apps.size() - 3 == 1 ? " other app." : " other apps.");
    }
    if (ko) return "놓친 알림이 " + std::to_string(count) + "개 있어요." + said;
    return (count == 1 ? std::string("You missed one notification.") : "You missed " + std::to_string(count) + " notifications.") + said;
}

// What clear_notifications did, said back.
std::string clearedSaid(const std::string& text, bool ko) {
    static const regex many("^Cleared (\\d+) notifications from (.+)\\.$");
    static const regex one("^Cleared the notification \"(.*)\" from (.+)\\.$");
    static const regex none("^There are no notifications from (.+)\\.$");
    static const regex which("^Say which app's notifications to clear.*They're from: (.+)\\.$");
    smatch m;
    if (std::regex_match(text, m, many))
        return ko ? fbx::xkit::tr(m[2].str()) + " 알림 " + m[1].str() + "개를 지웠어요." : "Cleared " + m[1].str() + " notifications from " + m[2].str() + ".";
    if (std::regex_match(text, m, one))
        return ko ? fbx::xkit::tr(m[2].str()) + " 알림을 지웠어요: \u201c" + m[1].str() + "\u201d." : "Cleared the notification from " + m[2].str() + ": \u201c" + m[1].str() + "\u201d.";
    if (std::regex_match(text, m, none))
        return ko ? m[1].str() + " 알림은 없어요." : "There are no notifications from " + m[1].str() + ".";
    static const regex several("^More than one app is called that: (.+)\\. Which one\\?$");
    if (ko && std::regex_match(text, m, several)) return "그런 이름의 앱이 여러 개예요: " + m[1].str() + ". 어느 것인가요?";
    if (ko && text.rfind("The desktop's own notifications", 0) == 0) return "데스크톱 자체의 알림은 하나씩만 지울 수 있어요.";
    if (std::regex_match(text, m, which))
        return ko ? "어느 앱 알림을 지울까요? 이런 앱에서 왔어요: " + m[1].str() + "."
                  : "Which app's notifications should I clear? They're from " + m[1].str() + ".";
    if (text.rfind("Say which app's", 0) == 0) return ko ? "지울 알림이 없어요." : "There are no notifications to clear.";
    return text;
}

}  // namespace

namespace {

// The morning summary, from runQuick's parts: "Good morning. It's Friday, December 25.
// Seoul: Clear, 3°C. Today: 10 AM Dentist, 5 PM Call Mom. You missed 2 notifications.
// Mail (2): …". A part that couldn't be read is left out (the calendar's is said).
std::string morningSaid(const std::string& packed, bool ko) {
    std::vector<std::string> part;
    for (size_t at = 0;;) {
        const size_t sep = packed.find('\x1f', at);
        part.push_back(packed.substr(at, sep == std::string::npos ? std::string::npos : sep - at));
        if (sep == std::string::npos) break;
        at = sep + 1;
    }
    if (part.size() != 6 || part[0] != "morning") return packed;
    const int today = std::atoi(part[1].c_str()), hour = std::atoi(part[2].c_str());
    const auto ok = [&](size_t i) { return !part[i].empty() && part[i][0] == '+'; };
    const auto text = [&](size_t i) { return part[i].empty() ? std::string() : part[i].substr(1); };
    std::string said;
    if (ko) said = std::string(hour >= 5 && hour < 12 ? "좋은 아침이에요." : hour >= 18 || hour < 5 ? "좋은 저녁이에요." : "안녕하세요.") +
                   " 오늘은 " + dateKo(today) + "이에요.";
    else said = std::string(hour >= 5 && hour < 12 ? "Good morning." : hour >= 18 || hour < 5 ? "Good evening." : "Good afternoon.") +
                " It's " + dateEn(today) + ".";
    // "Seoul: Clear, 3°C (feels like 1°C), humidity …": the place, the sky and the heat.
    static const regex weather("^(.*?): (.*?), (-?\\d+)°C.*$");
    smatch m;
    const std::string w = text(3);
    if (ok(3) && std::regex_match(w, m, weather)) {
        const std::string place = m[1].str(), sky = m[2].str(), heat = m[3].str() + "°C";
        if (ko) said += place.empty() ? " 날씨: " + sky + ", " + heat + "." : " " + place + " 날씨: " + sky + ", " + heat + ".";
        else said += place.empty() ? " Weather: " + sky + ", " + heat + "." : " Weather in " + place + ": " + sky + ", " + heat + ".";
    }
    if (ok(4)) {
        QuickCommand day;
        day.tool = "list_calendar_events";
        day.args.set("from_date", personal::dayText(today));
        day.args.set("to_date", personal::dayText(today));
        day.when_en = "today";
        day.when_ko = "오늘";
        std::string events = eventsSaid(day, {text(4)}, ko);
        // (the date was said above)
        const std::string dated = ko ? "오늘(" + dateKo(today) + ")" : "Today (" + dateEn(today) + ")";
        if (events.rfind(dated, 0) == 0) events = (ko ? "오늘" : "Today") + events.substr(dated.size());
        said += " " + events;
    } else {
        said += ko ? " 캘린더를 읽지 못했어요." : " I couldn't read the calendar.";
    }
    if (ok(5) && text(5).rfind("The person said no", 0) != 0) {
        const std::string n = noticesSaid(text(5), ko);
        if (n.rfind("You missed", 0) == 0 || n.rfind("놓친 알림", 0) == 0) said += " " + n;
        else said += ko ? " 새 알림은 없어요." : " No new notifications.";
    }
    return said;
}

}  // namespace

namespace {

// Why it wasn't done, said back (ToolOutput::not_done).
std::string notDoneSaid(const QuickCommand& q, ToolOutput::NotDone why, bool ko) {
    if (q.tool == "control_music" && why == ToolOutput::NotDone::DidntChange)
        return ko ? "플레이어가 그렇게 하지 않았어요." : "The player didn't do it.";
    using NotDone = ToolOutput::NotDone;
    const bool clock = q.tool == "set_timer" || q.tool == "set_alarm";
    switch (why) {
    case NotDone::Unanswered:
        if (ko) return std::string(clock ? "시계" : "설정") + "에서 허용할지 물었지만 답이 없어서, 아무것도 바꾸지 않았어요.";
        return std::string(clock ? "Clock" : "Settings") + " asked you to allow it and got no answer, so nothing was changed.";
    case NotDone::Stopped: return ko ? "중지했어요. 아무것도 바꾸지 않았어요." : "Stopped: nothing was changed.";
    case NotDone::CantHere:
        if (q.args["setting"].str() == "bluetooth") return ko ? "이 컴퓨터에는 블루투스 어댑터가 없어요." : "This computer has no Bluetooth adapter.";
        return ko ? "이 컴퓨터의 화면 밝기는 여기서 바꿀 수 없어요." : "This computer's screen brightness can't be set from here.";
    case NotDone::DidntChange:
        return ko ? "허용하셨지만 바뀌지 않았어요. 하드웨어가 받아들이지 않았을 수 있어요."
                  : "You allowed it, but it didn't change: the hardware may have refused.";
    case NotDone::No: break;
    }
    return {};
}

}  // namespace

std::string quickAnswer(const std::string& question, const QuickCommand& q, const ToolOutput& out) {
    const bool ko = hasHangul(question);
    if (q.tool == "calculate" || q.tool == "convert_units") return sumSaid(q, ko);
    if (out.text.rfind("notices:", 0) == 0) {   // "메일 알림 지워 줘": no such reminder, so its notifications
        QuickCommand n;
        n.tool = "clear_notifications";
        return quickAnswer(question, n, {out.text.substr(8), out.error});
    }
    if (out.error && (q.tool == "add_reminder" || q.tool == "move_reminder") && out.text.find("in the past") != std::string::npos)
        return ko ? "그 시간은 이미 지났어요. 언제 알려 드릴까요?" : "That time has already gone by. When should I remind you?";
    if (out.error && q.tool == "add_calendar_event" && out.text.find("in the past") != std::string::npos)
        return ko ? "그날은 이미 지났어요. 어느 날인지 다시 말해 주세요." : "That day has already gone by. Which day do you mean?";
    if (out.error) {
        if (!ko) return out.text;
        if (out.text.find("didn't answer") != std::string::npos) return "데스크톱이 응답하지 않았어요. 잠시 후 다시 해 주세요.";
        return "하지 못했어요. (" + out.text + ")";
    }
    if (out.not_done != ToolOutput::NotDone::No) return notDoneSaid(q, out.not_done, ko);
    if (out.text.rfind("The person said no", 0) == 0)
        return ko ? "알겠어요, 아무것도 바꾸지 않았어요." : "OK, nothing was changed.";
    const Json& a = q.args;
    if (q.tool == "set_timer") {
        const std::string len = lengthOf(a["minutes"].num(), ko);
        const std::string& label = a["label"].str();
        if (ko) return (label.empty() ? "" : label + " ") + len + " 타이머를 시작했어요.";
        return "Timer started: " + len + (label.empty() ? "" : " (" + label + ")") + ".";
    }
    if (q.tool == "set_alarm") {
        const std::string& r = a["repeat"].str();
        const std::string when = clockOf(a["time"].str(), ko);
        if (ko) {
            const std::string days = r == "weekdays" ? "평일 " : r == "weekends" ? "주말 " : r == "every day" ? "매일 " : "";
            return days + when + " 알람을 맞췄어요.";
        }
        const std::string days = r == "weekdays" ? ", on weekdays" : r == "weekends" ? ", on weekends" : r == "every day" ? ", every day" : "";
        return "Alarm set for " + when + days + ".";
    }
    if (q.tool == "set_volume") {
        static const regex pct("(\\d+)%");
        smatch m;
        const std::string level = std::regex_search(out.text, m, pct) ? m[1].str() : std::to_string(static_cast<int>(a["level"].num()));
        return ko ? "볼륨을 " + level + "%로 맞췄어요." : "Volume set to " + level + "%.";
    }
    if (q.tool == "control_music") {
        // (The song's names are a file's words: said as they are, between quotes.)
        const auto field = [&out](const char* name) {
            const std::string key = std::string("\n") + name + ": ";
            const size_t at = out.text.find(key);
            if (at == std::string::npos) return std::string();
            const size_t from = at + key.size();
            return out.text.substr(from, out.text.find('\n', from) - from);
        };
        const std::string title = field("title"), artist = field("artist");
        const std::string song = title.empty() ? "" : "\u201c" + title + "\u201d" + (artist.empty() ? "" : (ko ? " - " : " by ") + artist);
        const std::string& action = a["action"].str();
        if (out.text.rfind("No music player is open", 0) == 0)
            return ko ? "열려 있는 음악 플레이어가 없어요." : "No music player is open.";
        if (song.empty() && out.text.find("Nothing is loaded") != std::string::npos)
            return ko ? "플레이어에 곡이 없어요." : "Nothing is loaded in the player.";
        const bool playing = out.text.find("Playing.") != std::string::npos;
        if (action == "now_playing") {
            if (ko) return (playing ? "지금 나오는 곡은 " : "멈춰 있는 곡은 ") + song + "입니다.";
            return song + (playing ? " is playing." : " is paused.");
        }
        if (action == "pause") return ko ? "음악을 멈췄어요." : "Paused.";
        if (action == "play") return ko ? song + " 재생할게요." : "Playing " + song + ".";
        if (out.text.find("the same song from its start") != std::string::npos)
            return ko ? song + " 처음부터 다시 재생할게요." : "Starting " + song + " again.";
        if (ko) return (action == "next" ? "다음 곡은 " : "이전 곡은 ") + song + "입니다.";
        return (action == "next" ? "Next: " : "Back to ") + song + ".";
    }
    if (q.tool == "set_mute") {
        const bool muted = a["muted"].boolean();
        if (ko) return muted ? "소리를 껐어요." : "소리를 다시 켰어요.";
        return muted ? "Muted." : "Sound is back on.";
    }
    if (q.tool == "change_setting") {
        const std::string& k = a["setting"].str();
        const std::string& v = a["value"].str();
        if (k == "brightness") return ko ? "화면 밝기를 " + v + "%로 맞췄어요." : "Brightness set to " + v + "%.";
        if (k == "dark_mode") {
            if (ko) return v == "on" ? "다크 모드를 켰어요." : "다크 모드를 껐어요.";
            return v == "on" ? "Dark mode is on." : "Dark mode is off.";
        }
        if (ko) return v == "on" ? "블루투스를 켰어요." : "블루투스를 껐어요.";
        return v == "on" ? "Bluetooth is on." : "Bluetooth is off.";
    }
    if (q.tool == "list_calendar_events") return eventsSaid(q, out, ko);
    if (q.tool == "remember") {
        std::string what = a["text"].str();
        while (!what.empty() && std::string(".!").find(what.back()) != std::string::npos) what.pop_back();
        if (out.text == "already") return ko ? "이미 기억하고 있어요." : "I already remember that.";
        return ko ? "알겠어요, 기억할게요: " + what + "." : "OK, I'll remember that: " + what + ".";
    }
    if (q.tool == "forget") {
        if (out.text.rfind("forgot:", 0) != 0)
            return ko ? "그것에 대해 기억하고 있는 게 없어요." : "I don't remember anything about that.";
        std::string what = out.text.substr(7);
        while (!what.empty() && std::string(".!").find(what.back()) != std::string::npos) what.pop_back();
        return ko ? "잊었어요: " + what + "." : "OK, I've forgotten that: " + what + ".";
    }
    if (q.tool == "forget_everything") {
        if (out.text == "none") return ko ? "잊을 게 없어요. 기억해 달라고 하신 게 아직 없어요." : "There's nothing to forget: you haven't asked me to remember anything.";
        return ko ? "기억해 둔 것을 모두 잊었어요." : "OK, I've forgotten everything you asked me to remember.";
    }
    if (q.tool == "list_memories") {
        std::vector<std::string> items;
        for (size_t at = 0; at < out.text.size();) {
            size_t nl = out.text.find('\n', at);
            if (nl == std::string::npos) nl = out.text.size();
            std::string line = out.text.substr(at, nl - at);
            at = nl + 1;
            while (!line.empty() && std::string(".!").find(line.back()) != std::string::npos) line.pop_back();
            if (!line.empty()) items.push_back(line);
        }
        if (items.empty()) return ko ? "아직 기억해 달라고 하신 게 없어요." : "You haven't asked me to remember anything yet.";
        std::string said = ko ? "기억하고 있는 것: " : "Here's what I remember: ";
        for (size_t i = 0; i < items.size() && i < 20; ++i) said += (i ? "; " : "") + items[i];
        said += ".";
        if (items.size() > 20)
            said += ko ? " 외 " + std::to_string(items.size() - 20) + "개는 대화 목록(Chats)에서 볼 수 있어요."
                       : " And " + std::to_string(items.size() - 20) + " more, in Chats.";
        return said;
    }
    // "2026-12-22 17:00 Call Mom", and for one that repeats a tab and how.
    const auto titleOf = [](const std::string& line) { return line.substr(17, line.find('\t') == std::string::npos ? std::string::npos : line.find('\t') - 17); };
    const auto ruleOf = [](const std::string& line) { const size_t t = line.find('\t'); return t == std::string::npos ? std::string() : line.substr(t + 1); };
    if (q.tool == "morning_summary") return morningSaid(out.text, ko);
    if (q.tool == "list_notifications") return noticesSaid(out.text, ko);
    if (q.tool == "clear_notifications") return clearedSaid(out.text, ko);
    if (q.tool == "list_reminders") {
        std::vector<std::string> said;
        for (size_t at = 0; at < out.text.size();) {
            size_t nl = out.text.find('\n', at);
            if (nl == std::string::npos) nl = out.text.size();
            const std::string line = out.text.substr(at, nl - at);
            at = nl + 1;
            if (line.size() <= 17) continue;
            const std::string rule = ruleOf(line);
            if (rule.empty()) said.push_back(reminderWhen(line, ko) + (ko ? " " : ", ") + titleOf(line));
            else said.push_back(titleOf(line) + " (" + rule + (ko ? ", 다음: " : ", next ") + reminderWhen(line, ko) + ")");
        }
        if (said.empty()) return ko ? "설정된 알림이 없어요." : "You don't have any reminders.";
        std::string list;
        for (size_t i = 0; i < said.size() && i < 10; ++i) list += (i ? (ko ? ", " : "; ") : "") + said[i];
        if (said.size() > 10) list += ko ? " 외 " + std::to_string(said.size() - 10) + "개" : "; and " + std::to_string(said.size() - 10) + " more";
        if (ko) return "알림이 " + std::to_string(said.size()) + "개 있어요: " + list + ".";
        return (said.size() == 1 ? std::string("You have one reminder: ") : "You have " + std::to_string(said.size()) + " reminders: ") + list + ".";
    }
    if (q.tool == "cancel_reminder") {
        if (out.text.rfind("canceled:", 0) != 0) return ko ? "그런 알림을 찾지 못했어요." : "I couldn't find a reminder like that.";
        const std::string line = out.text.substr(9);
        if (line.size() < 17) return out.text;
        if (!ruleOf(line).empty()) {
            if (ko) return "반복 알림을 그만했어요: " + titleOf(line) + " (" + ruleOf(line) + ").";
            return "Stopped the reminder: " + titleOf(line) + " (" + ruleOf(line) + ").";
        }
        if (ko) return reminderWhen(line, true) + " 알림을 취소했어요: " + titleOf(line) + ".";
        return "Canceled the reminder: " + titleOf(line) + " (" + reminderWhen(line, false) + ").";
    }
    if (q.tool == "skip_reminder") {
        const bool once = out.text.rfind("once:", 0) == 0;
        if (!once && out.text.rfind("skipped:", 0) != 0) return ko ? "그런 알림을 찾지 못했어요." : "I couldn't find a reminder like that.";
        const std::string line = out.text.substr(once ? 5 : 8);
        if (line.size() < 17) return out.text;
        if (once) {
            if (ko) return "그 알림은 반복되지 않아요(" + reminderWhen(line, true) + "). 없애려면 취소해 달라고 말해 주세요.";
            return "That reminder doesn't repeat (" + reminderWhen(line, false) + "). Say cancel to remove it.";
        }
        if (ko) return reminderWhen(line, true) + " 알림은 건너뛸게요: " + titleOf(line) + ".";
        return "OK, I'll skip it " + reminderWhen(line, false) + ": " + titleOf(line) + ".";
    }
    if (q.tool == "move_reminder" || q.tool == "snooze_reminder") {
        const bool moved = q.tool == "move_reminder";
        const std::string head = moved ? "moved:" : "snoozed:";
        if (out.text.rfind(head, 0) != 0) {
            if (!moved && a["about"].str().empty())
                return ko ? "방금 울린 알림이 없어요. 어떤 알림인지 말해 주세요." : "No reminder went off in the last hour. Say which one.";
            return ko ? "그런 알림을 찾지 못했어요." : "I couldn't find a reminder like that.";
        }
        const std::string line = out.text.substr(head.size());
        if (line.size() < 17) return out.text;
        if (!ruleOf(line).empty()) {   // (all of them, at a new time)
            const int h = std::stoi(line.substr(11, 2)), mi = std::stoi(line.substr(14, 2));
            if (ko) return "앞으로 " + timeSaid(h, mi, true) + "에 알려 드릴게요: " + titleOf(line) + " (" + ruleOf(line) + ").";
            return "OK, from now on I'll remind you at " + timeSaid(h, mi, false) + ": " + titleOf(line) + " (" + ruleOf(line) + ").";
        }
        if (ko) return reminderWhen(line, true) + "에 다시 알려 드릴게요: " + titleOf(line) + ".";
        return "OK, I'll remind you " + reminderWhen(line, false) + " instead: " + titleOf(line) + ".";
    }
    if (q.tool == "add_reminder") {
        if (out.text == "when")
            return ko ? "언제 알려 드릴까요? \u201c5시에\u201d나 \u201c30분 후에\u201d처럼 시간을 넣어 다시 말해 주세요."
                      : "When should I remind you? Say it again with a time, like \u201cat 5\u201d or \u201cin 30 minutes\u201d.";
        const std::string& title = a["title"].str();
        if (ko) return q.when_ko + "에 알려 드릴게요: " + title + ".";
        return "OK, I'll remind you " + q.when_en + ": " + title + ".";
    }
    if (q.tool == "add_calendar_event") {
        const int day = personal::dayFrom(a["date"].str());
        const std::string& start = a["start_time"].str();
        const std::string at = start.empty() ? "" : timeSaid(std::stoi(start.substr(0, 2)), std::stoi(start.substr(3, 2)), ko);
        if (ko) return dateKo(day) + (at.empty() ? "" : " " + at) + "에 \u2018" + a["title"].str() + "\u2019 일정을 추가했어요.";
        return "Added \u201c" + a["title"].str() + "\u201d on " + dateEn(day) + (at.empty() ? " (all day)" : " at " + at) + ".";
    }
    return out.text;
}

std::string quickNote(const QuickCommand& q, const ToolOutput& out) {
    return "(Checked with " + q.tool + ": " + out.text + ")";
}

}  // namespace assistant
