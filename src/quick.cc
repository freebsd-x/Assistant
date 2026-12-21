#include "quick.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <regex>

namespace assistant {

namespace {

// (std::regex reads UTF-8 as bytes: a Korean word is matched as written, and a
// '?' never follows one directly, only a group.)
using std::regex;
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
        "(?: (?:tomorrow|today|tonight|tomorrow morning|in the morning|in the evening))?"
        "(?: (every day|daily|on weekdays|weekdays|every weekday|on weekends|weekends|every weekend))?$");
    if (std::regex_match(s, m, en)) {
        int h = std::stoi(m[1].str());
        const int mi = m[2].matched ? std::stoi(m[2].str()) : 0;
        const std::string ap = m[3].str();
        if (!ap.empty()) {
            if (h < 1 || h > 12) return std::nullopt;
            if (ap[0] == 'p' && h != 12) h += 12;
            if (ap[0] == 'a' && h == 12) h = 0;
        }
        const std::string r = m[4].str();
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
    const std::string part = m[2].str();
    if ((part == "오후" || part == "저녁" || part == "밤") && h < 12) h += 12;
    if ((part == "아침" || part == "오전" || part == "새벽") && h == 12) h = 0;
    const std::string r = m[1].str();
    // (a repeat may come after the time too: "6시 50분 평일")
    const std::string rest = when.substr(when.rfind(' ') == std::string::npos ? 0 : when.rfind(' ') + 1);
    std::string repeat = "once";
    if (r.rfind("평일", 0) == 0 || r == "주중" || rest.rfind("평일", 0) == 0) repeat = "weekdays";
    else if (r.rfind("주말", 0) == 0 || rest.rfind("주말", 0) == 0) repeat = "weekends";
    else if (r.rfind("매일", 0) == 0 || rest.rfind("매일", 0) == 0) repeat = "every day";
    return make(h, mi, repeat);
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

}  // namespace

std::optional<QuickCommand> quickCommand(const std::string& question) {
    const std::string s = normal(question);
    if (s.empty() || s.size() > 120) return std::nullopt;
    if (auto q = timer(s)) return q;
    if (auto q = alarm(s)) return q;
    if (auto q = sound(s)) return q;
    if (auto q = setting(s)) return q;
    if (auto q = weather(s)) return q;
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
    return runTool(q.tool, q.args);
}

std::string quickAnswer(const std::string& question, const QuickCommand& q, const ToolOutput& out) {
    const bool ko = hasHangul(question);
    if (out.error) return out.text;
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
    return out.text;
}

std::string quickNote(const QuickCommand& q, const ToolOutput& out) {
    return "(Checked with " + q.tool + ": " + out.text + ")";
}

}  // namespace assistant
