#include "chat.h"

#include "http.h"
#include "store.h"

#include <xkit/application.h>

#include <thread>

namespace assistant {

namespace {

constexpr const char* kAnthropicVersion = "2026-10-21";
// Refusal fallbacks: if a safety classifier declines, the API reruns the turn
// on a fallback model it picks, inside the same call.
constexpr const char* kFallbackBeta = "server-side-fallback-2026-07-01";
constexpr int         kMaxToolRounds = 12;   // one question can't loop forever

constexpr const char* kSystemPrompt =
    "You are the assistant built into FreeBSD-X, a desktop for FreeBSD. You talk with the "
    "person using this computer through a small chat window. Answer briefly and plainly: a "
    "sentence or a short paragraph, no Markdown headings or tables (the window shows plain "
    "text). Use the tools when the person's request needs this computer's information or "
    "should change something on it: their notes, their calendar, the weather, the time. "
    "Before adding a calendar event, make sure you know the date and time; ask if the "
    "person didn't say, and use get_current_time to resolve words like \"tomorrow\". After a "
    "tool changes something, say in one line what was done. If no tool can do what was "
    "asked, say so instead of guessing.";

Json obj(std::initializer_list<std::pair<const char*, Json>> fields) {
    Json o = Json::object();
    for (const auto& [k, v] : fields) o.set(k, v);
    return o;
}

}  // namespace

// ── Claude's Messages API ─────────────────────────────────────────────────────

std::string requestPath(const ServerConfig& c) {
    return c.protocol == Protocol::Anthropic ? "/messages" : "/chat/completions";
}

std::vector<std::string> requestHeaders(const ServerConfig& c) {
    std::vector<std::string> h;
    if (c.protocol == Protocol::Anthropic) {
        if (!c.key.empty()) h.push_back("x-api-key: " + c.key);
        h.push_back(std::string("anthropic-version: ") + kAnthropicVersion);
        if (c.fallbacks) h.push_back(std::string("anthropic-beta: ") + kFallbackBeta);
    } else if (!c.key.empty()) {
        h.push_back("authorization: Bearer " + c.key);
    }
    return h;
}

Json anthropicRequest(const ServerConfig& c, const char* system, const Json& messages) {
    const bool official = c.id == "anthropic";
    Json body = Json::object();
    body.set("model", c.model);
    body.set("max_tokens", 16000);
    body.set("system", system);
    body.set("cache_control", obj({{"type", "ephemeral"}}));   // reuse the history's prefix
    if (official) body.set("output_config", obj({{"effort", "medium"}}));
    if (c.fallbacks) body.set("fallbacks", "default");
    Json tools = Json::array();
    for (const ToolSpec& t : toolSpecs()) {
        Json d = obj({{"name", t.name}, {"description", t.description}, {"input_schema", t.schema}});
        if (official) d.set("strict", true);
        tools.push(std::move(d));
    }
    body.set("tools", std::move(tools));
    body.set("messages", messages);
    return body;
}

Reply readAnthropic(const Json& resp) {
    Reply r;
    if (!resp["content"].isArray()) { r.error = "the answer couldn't be read"; return r; }
    const std::string stop = resp["stop_reason"].str();
    r.refused = stop == "refusal";
    r.cut_off = stop == "max_tokens";
    // The content goes back unchanged (thinking blocks included): the API
    // checks that history is only ever appended to.
    r.message = obj({{"role", "assistant"}, {"content", resp["content"]}});
    for (const Json& block : resp["content"].items()) {
        if (block["type"].str() == "text") r.text += block["text"].str();
        else if (block["type"].str() == "tool_use" && stop == "tool_use")
            r.calls.push_back({block["id"].str(), block["name"].str(), block["input"], {}});
    }
    r.text = trim(r.text);
    return r;
}

Json anthropicResults(const std::vector<ToolCall>& calls, const std::vector<ToolOutput>& outputs) {
    Json results = Json::array();
    for (size_t i = 0; i < calls.size(); ++i) {
        Json tr = obj({{"type", "tool_result"}, {"tool_use_id", calls[i].id}, {"content", outputs[i].text}});
        if (outputs[i].error) tr.set("is_error", true);
        results.push(std::move(tr));
    }
    return obj({{"role", "user"}, {"content", std::move(results)}});
}

// ── The chat-completions API (OpenAI, Gemini, Ollama, llama.cpp…) ────────────

Json openAiRequest(const ServerConfig& c, const char* system, const Json& messages, bool with_tools) {
    Json body = Json::object();
    body.set("model", c.model);
    Json all = Json::array();
    all.push(obj({{"role", "system"}, {"content", system}}));
    for (const Json& m : messages.items()) all.push(m);
    body.set("messages", std::move(all));
    if (with_tools) {
        Json tools = Json::array();
        for (const ToolSpec& t : toolSpecs())
            tools.push(obj({{"type", "function"},
                            {"function", obj({{"name", t.name}, {"description", t.description}, {"parameters", t.schema}})}}));
        body.set("tools", std::move(tools));
    }
    return body;
}

Reply readOpenAi(const Json& resp) {
    Reply r;
    const Json& choice = resp["choices"][0];
    const Json& msg = choice["message"];
    if (!msg.isObject()) { r.error = "the answer couldn't be read"; return r; }
    const std::string finish = choice["finish_reason"].str();
    r.cut_off = finish == "length";
    r.refused = finish == "content_filter";
    if (msg["content"].isString()) {
        r.text = msg["content"].str();
    } else {   // some servers send a list of parts
        for (const Json& part : msg["content"].items())
            if (part["type"].str() == "text") r.text += part["text"].str();
    }
    r.text = trim(r.text);

    // Kept as a plain message, with an id on every call (not every server gives one).
    Json calls = Json::array();
    for (const Json& tc : msg["tool_calls"].items()) {
        ToolCall call;
        call.id = tc["id"].str().empty() ? "call_" + std::to_string(r.calls.size() + 1) : tc["id"].str();
        call.name = tc["function"]["name"].str();
        const Json& args = tc["function"]["arguments"];
        std::string args_text;
        if (args.isString()) {
            args_text = args.str();
            if (trim(args_text).empty()) call.input = Json::object();
            else if (!Json::parse(args_text, call.input) || !call.input.isObject()) {
                call.bad_input = args_text;
                call.input = Json::object();
            }
        } else if (args.isObject()) {   // Ollama sends the object itself
            call.input = args;
            args_text = args.dump();
        } else {
            call.input = Json::object();
            args_text = "{}";
        }
        calls.push(obj({{"id", call.id}, {"type", "function"},
                        {"function", obj({{"name", call.name}, {"arguments", args_text.empty() ? "{}" : args_text}})}}));
        r.calls.push_back(std::move(call));
    }
    r.message = obj({{"role", "assistant"}, {"content", r.text.empty() && !r.calls.empty() ? Json() : Json(r.text)}});
    if (!r.calls.empty()) r.message.set("tool_calls", std::move(calls));
    return r;
}

std::vector<Json> openAiResults(const std::vector<ToolCall>& calls, const std::vector<ToolOutput>& outputs) {
    std::vector<Json> out;
    for (size_t i = 0; i < calls.size(); ++i)
        out.push_back(obj({{"role", "tool"}, {"tool_call_id", calls[i].id},
                           {"content", outputs[i].error ? "Error: " + outputs[i].text : outputs[i].text}}));
    return out;
}

// ── The conversation ──────────────────────────────────────────────────────────

bool Conversation::configure(const ServerConfig& c) {
    std::lock_guard l(m_);
    const bool same = configured_ && c.id == config_.id && c.protocol == config_.protocol &&
                      urlText(c.url) == urlText(config_.url);
    const bool had = messages_.size() > 0;
    if (!same) {
        messages_ = Json::array();
        tools_unsupported_ = false;
    } else if (c.model != config_.model) {
        tools_unsupported_ = false;   // another model may use them
    }
    config_ = c;
    configured_ = true;
    return !same && had;
}

bool Conversation::configured() const { std::lock_guard l(m_); return configured_; }
ServerConfig Conversation::config() const { std::lock_guard l(m_); return config_; }

void Conversation::clear() {
    std::lock_guard l(m_);
    if (!busy_) messages_ = Json::array();
}

void Conversation::ask(const std::string& text, Callbacks cb) {
    if (busy_.exchange(true)) return;
    cancelled_ = false;
    std::thread([this, text, cb = std::move(cb)] {
        runTurn(text, cb);
        busy_ = false;
        fbx::xkit::XApplication::post(cb.finished);
    }).detach();
}

void Conversation::runTurn(const std::string& text, const Callbacks& cb) {
    const auto status = [&cb](std::string s) {
        fbx::xkit::XApplication::post([f = cb.status, s = std::move(s)] { f(s); });
    };
    ServerConfig c;
    Json messages;
    bool with_tools;
    {
        std::lock_guard l(m_);
        c = config_;
        messages = messages_;
        with_tools = !tools_unsupported_;
    }
    const std::string who = c.speaker;
    // The turn joins the history only if it completes: a failed request leaves
    // the conversation as it was, so it can simply be asked again.
    messages.push(obj({{"role", "user"}, {"content", text}}));

    for (int round = 0; round < kMaxToolRounds; ++round) {
        if (cancelled_) { status("Stopped."); return; }
        const Json body = c.protocol == Protocol::Anthropic ? anthropicRequest(c, kSystemPrompt, messages)
                                                            : openAiRequest(c, kSystemPrompt, messages, with_tools);
        HttpResult r = postJson(c.url, requestPath(c), requestHeaders(c), body.dump(), cancelled_);
        if (cancelled_) { status("Stopped."); return; }
        if (!r.error.empty()) { status("Couldn't reach " + who + ": " + r.error); return; }
        if (r.status == 400 && c.protocol == Protocol::OpenAi && with_tools &&
            describeHttpError(r, who).find("tool") != std::string::npos) {
            // A local model that can't use tools: answer without them.
            with_tools = false;
            { std::lock_guard l(m_); tools_unsupported_ = true; }
            status("This model can't use tools: it will answer, but can't check your notes, calendar or weather.");
            --round;
            continue;
        }
        if (r.status < 200 || r.status >= 300) { status(describeHttpError(r, who)); return; }

        Json resp;
        if (!Json::parse(r.body, resp)) { status(who + "'s answer couldn't be read."); return; }
        Reply reply = c.protocol == Protocol::Anthropic ? readAnthropic(resp) : readOpenAi(resp);
        if (!reply.error.empty()) { status(who + ": " + reply.error + "."); return; }
        if (reply.refused) { status(who + " declined to answer that."); return; }
        messages.push(reply.message);
        if (!reply.text.empty())
            fbx::xkit::XApplication::post([f = cb.say, who, t = reply.text] { f(who, t); });
        if (reply.cut_off) status("(The answer was cut off: it ran too long.)");
        if (reply.calls.empty()) {
            std::lock_guard l(m_);
            messages_ = std::move(messages);
            return;
        }

        std::vector<ToolOutput> outputs;
        for (const ToolCall& call : reply.calls) {
            status(toolActivity(call.name) + "…");
            outputs.push_back(call.bad_input.empty() ? runTool(call.name, call.input)
                                                     : ToolOutput{"The arguments weren't valid JSON.", true});
        }
        if (c.protocol == Protocol::Anthropic) {
            messages.push(anthropicResults(reply.calls, outputs));
        } else {
            for (Json& m : openAiResults(reply.calls, outputs)) messages.push(std::move(m));
        }
    }
    status("Stopped: that took too many steps.");
}

}  // namespace assistant
