#include "tools.h"

#include <xkit/application.h>
#include <xkit/xbus_client.h>
#include <shared/protocol.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <optional>

using namespace fbx::xkit;
using namespace fbx::shared;

namespace assistant {

namespace {

// ── Calling desktop services from the worker thread ──────────────────────────

XBusClient* g_xbus = nullptr;   // set on the UI thread before any tool runs

// Sends one request on the UI thread and waits here for its reply payload.
std::optional<std::vector<uint8_t>> callService(const char* service, uint32_t opcode,
                                                const void* payload, size_t size,
                                                std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
    struct Wait {
        std::mutex m;
        std::condition_variable cv;
        bool done = false;
        std::vector<uint8_t> reply;
    };
    auto w = std::make_shared<Wait>();
    std::vector<uint8_t> req(static_cast<const uint8_t*>(payload), static_cast<const uint8_t*>(payload) + size);
    XApplication::post([w, service, opcode, req = std::move(req)] {
        if (!g_xbus) return;
        g_xbus->Call(service, opcode, {req.data(), req.size()}, [w](const XBusMessage& r) {
            std::lock_guard l(w->m);
            w->reply.assign(r.payload_, r.payload_ + sizeof(r.payload_));
            w->done = true;
            w->cv.notify_all();
        });
    });
    std::unique_lock l(w->m);
    if (!w->cv.wait_for(l, timeout, [&] { return w->done; })) return std::nullopt;
    return w->reply;
}

template <typename T>
T replyAs(const std::vector<uint8_t>& r) {
    T out{};
    std::memcpy(&out, r.data(), std::min(sizeof(T), r.size()));
    return out;
}

// Copies at most cap-1 bytes, never cutting a UTF-8 character in half.
void copyField(char* dst, size_t cap, const std::string& src) {
    size_t n = std::min(src.size(), cap - 1);
    while (n > 0 && n < src.size() && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

std::string field(const char* s, size_t cap) { return std::string(s, strnlen(s, cap)); }

// ── Tools ─────────────────────────────────────────────────────────────────────

Json strictObject(Json props, std::initializer_list<const char*> required) {
    Json schema = Json::object();
    schema.set("type", "object");
    schema.set("properties", std::move(props));
    Json req = Json::array();
    for (const char* r : required) req.push(r);
    schema.set("required", std::move(req));
    schema.set("additionalProperties", false);
    return schema;
}

Json prop(const char* type, const char* description) {
    Json p = Json::object();
    p.set("type", type);
    p.set("description", description);
    return p;
}

}  // namespace

const std::vector<ToolSpec>& toolSpecs() {
    static const std::vector<ToolSpec> specs = [] {
        std::vector<ToolSpec> t;
        t.push_back({"get_current_time", "The current local date, time, weekday and time zone on this computer.",
                     strictObject(Json::object(), {})});
        t.push_back({"get_weather", "Current weather where the person is (the location set in the Weather app).",
                     strictObject(Json::object(), {})});

        Json note = Json::object();
        note.set("title", prop("string", "Short title, up to about 55 characters."));
        note.set("body", prop("string", "The note's text, up to about 160 characters."));
        t.push_back({"create_note", "Add a new note to the person's Notes.", strictObject(std::move(note), {"title", "body"})});

        Json search = Json::object();
        search.set("query", prop("string", "Words to look for in note titles and text (case is ignored)."));
        t.push_back({"search_notes", "Find the person's notes that contain some words. Returns up to 10.",
                     strictObject(std::move(search), {"query"})});

        Json ev = Json::object();
        ev.set("title", prop("string", "What the event is."));
        ev.set("date", prop("string", "Date as YYYY-MM-DD."));
        ev.set("start_time", prop("string", "Start as 24-hour HH:MM; \"\" for an all-day event."));
        ev.set("end_time", prop("string", "End as 24-hour HH:MM; \"\" for all-day or if unknown (one hour is used)."));
        ev.set("location", prop("string", "Where, or \"\"."));
        ev.set("reminder_minutes", prop("integer", "Remind this many minutes before; 0 for no reminder."));
        t.push_back({"add_calendar_event", "Add an event to the person's Calendar.",
                     strictObject(std::move(ev), {"title", "date", "start_time", "end_time", "location", "reminder_minutes"})});
        return t;
    }();
    return specs;
}

namespace {

ToolOutput toolTime() {
    time_t now = std::time(nullptr);
    struct tm lt{};
    localtime_r(&now, &lt);
    char buf[96];
    std::strftime(buf, sizeof(buf), "%A %Y-%m-%d %H:%M, time zone %Z (UTC%z)", &lt);
    return {buf};
}

ToolOutput toolWeather() {
    auto r = callService("com.freebsdx.Weather", static_cast<uint32_t>(WeatherOpcode::GetCurrent), nullptr, 0);
    if (!r) return {"The weather service didn't answer.", true};
    auto w = replyAs<WeatherCondition>(*r);
    if (!w.city_[0] && !w.condition_[0]) return {"No weather yet: the location may not be set in the Weather app.", true};
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s: %s, %d°C (feels like %d°C), humidity %u%%, wind %u km/h %s, UV index %u",
                  field(w.city_, sizeof(w.city_)).c_str(), field(w.condition_, sizeof(w.condition_)).c_str(),
                  w.temp_c_, w.feels_c_, w.humidity_, w.wind_kph_, field(w.wind_dir_, sizeof(w.wind_dir_)).c_str(),
                  w.uv_index_);
    return {buf};
}

ToolOutput toolCreateNote(const Json& in) {
    NoteEntry e{};
    copyField(e.title_, sizeof(e.title_), in["title"].str());
    copyField(e.body_, sizeof(e.body_), in["body"].str());
    auto r = callService("com.freebsdx.Notes", static_cast<uint32_t>(NotesOpcode::Add), &e, sizeof(e));
    if (!r) return {"The Notes service didn't answer.", true};
    auto s = replyAs<NotesStatusResponse>(*r);
    if (!s.success_) return {"Notes refused the new note.", true};
    std::string out = "Note saved (id " + std::to_string(s.id_) + ").";
    if (in["title"].str().size() >= sizeof(e.title_) || in["body"].str().size() >= sizeof(e.body_))
        out += " It was shortened to fit: titles hold 59 bytes, text 163.";
    return {out};
}

ToolOutput toolSearchNotes(const Json& in) {
    // The service answers one note per page.
    Json found = Json::array();
    for (uint32_t page = 0; page < 10; ++page) {
        NotesSearchRequest req{};
        req.page_ = page;
        copyField(req.query_, sizeof(req.query_), in["query"].str());
        auto r = callService("com.freebsdx.Notes", static_cast<uint32_t>(NotesOpcode::Search), &req, sizeof(req));
        if (!r) return {"The Notes service didn't answer.", true};
        auto p = replyAs<NotesListPage>(*r);
        if (p.count_ == 0) break;
        Json n = Json::object();
        n.set("id", static_cast<int64_t>(p.entry_.id_));
        n.set("title", field(p.entry_.title_, sizeof(p.entry_.title_)));
        n.set("text", field(p.entry_.body_, sizeof(p.entry_.body_)));
        found.push(std::move(n));
        if (!p.has_more_) break;
    }
    if (found.size() == 0) return {"No notes match."};
    return {found.dump()};
}

bool parseHourMinute(const std::string& s, uint8_t& h, uint8_t& m) {
    int hh, mm;
    if (std::sscanf(s.c_str(), "%d:%d", &hh, &mm) != 2 || hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
    h = static_cast<uint8_t>(hh);
    m = static_cast<uint8_t>(mm);
    return true;
}

ToolOutput toolAddEvent(const Json& in) {
    CalendarEvent ev{};
    int y, mo, d;
    if (std::sscanf(in["date"].str().c_str(), "%d-%d-%d", &y, &mo, &d) != 3 || y < 1970 || y > 9999 ||
        mo < 1 || mo > 12 || d < 1 || d > 31)
        return {"The date must be YYYY-MM-DD.", true};
    ev.year_ = static_cast<uint16_t>(y);
    ev.month_ = static_cast<uint8_t>(mo);
    ev.day_ = static_cast<uint8_t>(d);
    const std::string& start = in["start_time"].str();
    if (start.empty()) {
        ev.all_day_ = 1;
    } else {
        if (!parseHourMinute(start, ev.hour_, ev.minute_)) return {"start_time must be HH:MM (24-hour).", true};
        const std::string& end = in["end_time"].str();
        if (end.empty()) {
            ev.end_hour_ = static_cast<uint8_t>(ev.hour_ < 23 ? ev.hour_ + 1 : 23);
            ev.end_minute_ = ev.hour_ < 23 ? ev.minute_ : 59;
        } else if (!parseHourMinute(end, ev.end_hour_, ev.end_minute_)) {
            return {"end_time must be HH:MM (24-hour).", true};
        }
    }
    const double rem = in["reminder_minutes"].num(0);
    ev.reminder_min_ = static_cast<uint16_t>(rem < 0 ? 0 : rem > 10080 ? 10080 : rem);
    copyField(ev.title_, sizeof(ev.title_), in["title"].str());
    copyField(ev.location_, sizeof(ev.location_), in["location"].str());
    auto r = callService("com.freebsdx.Calendar", static_cast<uint32_t>(CalendarOpcode::AddEvent), &ev, sizeof(ev));
    if (!r) return {"The Calendar service didn't answer.", true};
    auto ack = replyAs<CalendarEvent>(*r);
    if (ack.id_ == 0) return {"Calendar refused the event.", true};
    return {"Event added to the calendar (id " + std::to_string(ack.id_) + ")."};
}

}  // namespace

ToolOutput runTool(const std::string& name, const Json& input) {
    if (name == "get_current_time") return toolTime();
    if (name == "get_weather") return toolWeather();
    if (name == "create_note") return toolCreateNote(input);
    if (name == "search_notes") return toolSearchNotes(input);
    if (name == "add_calendar_event") return toolAddEvent(input);
    return {"No such tool: " + name, true};
}

std::string toolActivity(const std::string& name) {
    if (name == "get_current_time") return "checking the time";
    if (name == "get_weather") return "checking the weather";
    if (name == "create_note") return "saving a note";
    if (name == "search_notes") return "searching your notes";
    if (name == "add_calendar_event") return "adding a calendar event";
    return name;
}

void setToolBus(XBusClient* xbus) { g_xbus = xbus; }

}  // namespace assistant
