// Server choices and both ways of speaking to servers, without a network:
// addresses, saved settings, requests built and answers read.
#include "../src/chat.h"
#include "../src/servers.h"

#include <cstdio>
#include <string>

using namespace assistant;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static Json parsed(const char* text) {
    Json j;
    if (!Json::parse(text, j)) { std::fprintf(stderr, "FAIL: test JSON doesn't parse: %s\n", text); ++g_failed; }
    return j;
}

static void addresses() {
    Url u;
    std::string why;
    CHECK(parseUrl("https://api.anthropic.com/v1", u, why) && u.https && u.host == "api.anthropic.com" && u.port == 443 && u.path == "/v1");
    CHECK(parseUrl("HTTPS://API.OpenAI.com/v1/", u, why) && u.host == "api.openai.com" && u.path == "/v1");
    CHECK(parseUrl("http://localhost:11434/v1", u, why) && !u.https && u.port == 11434);
    CHECK(parseUrl("http://192.168.1.20:8080/v1", u, why) && u.host == "192.168.1.20");
    CHECK(parseUrl("https://gpu.example.com:8443", u, why) && u.port == 8443 && u.path.empty());
    CHECK(urlText(u) == "https://gpu.example.com:8443");
    // Refused, each with a reason.
    for (const char* no : {"api.openai.com/v1", "ftp://x.com", "http://api.openai.com/v1",   // a key in the clear
                           "https://x.com:22", "https://x.com:80", "https://user@x.com", "https://[::1]:8080",
                           "https://x.com:99999", "https://x.com:abc", "https:///v1", "https://x.com/a b", "https://x.com/?q"}) {
        why.clear();
        CHECK(!parseUrl(no, u, why));
        CHECK(!why.empty());
    }
    CHECK(isLocalHost("localhost") && isLocalHost("127.0.0.1") && isLocalHost("10.1.2.3") && isLocalHost("172.20.0.5"));
    CHECK(isLocalHost("gpu-box.lan") && isLocalHost("nas.local"));
    CHECK(!isLocalHost("172.32.0.1") && !isLocalHost("8.8.8.8") && !isLocalHost("example.com") && !isLocalHost("127.0.0.1.evil.com"));
}

static void settings() {
    // Claude with no model chosen: Haiku, without fallbacks.
    Settings s;
    s.of("anthropic").key = "sk-ant-x";
    ServerConfig c;
    std::string why;
    CHECK(resolve(s, c, why) && c.model == "claude-haiku-5-5" && !c.fallbacks && c.url.host == "api.anthropic.com");
    s.of("anthropic").model = "claude-opus-5-5";
    CHECK(resolve(s, c, why) && c.model == "claude-opus-5-5" && c.fallbacks);

    // A key is needed for a cloud service, not for a local one; a model always.
    s.server = "openai";
    CHECK(!resolve(s, c, why) && why.find("key") != std::string::npos);
    s.of("openai").key = "sk-x";
    CHECK(!resolve(s, c, why) && why.find("model") != std::string::npos);
    s.of("openai").model = "some-model";
    CHECK(resolve(s, c, why) && c.protocol == Protocol::OpenAi && c.url.path == "/v1");
    s.server = "ollama";
    s.of("ollama").model = "llama3.2";
    CHECK(resolve(s, c, why) && c.url.host == "localhost" && c.url.port == 11434 && c.key.empty());
    s.server = "custom-openai";
    CHECK(!resolve(s, c, why) && why.find("address") != std::string::npos);
    s.of("custom-openai") = {"http://8.8.8.8:8080/v1", "m", ""};
    CHECK(!resolve(s, c, why));   // plain http to the internet

    // Kept and read back; unknown servers are dropped.
    Json j = s.toJson();
    j.set("server", "ollama");
    Json saved;
    CHECK(Json::parse(j.dump(), saved));
    Json servers = saved["servers"];
    Settings back = Settings::fromJson(saved);
    CHECK(back.server == "ollama" && back.get("openai").key == "sk-x" && back.get("ollama").model == "llama3.2");
    CHECK(Settings::fromJson(parsed(R"({"server":"gone","servers":{"gone":{"key":"k"}}})")).server == "anthropic");
    CHECK(Settings::fromJson(parsed(R"({"servers":{"gone":{"key":"k"}}})")).get("gone").key.empty());
}

static void anthropic() {
    ServerConfig c;
    c.id = "anthropic";
    c.protocol = Protocol::Anthropic;
    c.model = "claude-opus-5-5";
    c.key = "sk-ant-x";
    c.fallbacks = true;
    Json msgs = parsed(R"([{"role":"user","content":"hi"}])");
    Json body = anthropicRequest(c, "sys", msgs);
    CHECK(body["model"].str() == "claude-opus-5-5" && body["system"].str() == "sys");
    CHECK(body["fallbacks"].str() == "default" && body["output_config"]["effort"].str() == "medium");
    CHECK(body["tools"].size() == toolSpecs().size() && body["tools"][0]["strict"].boolean());
    CHECK(requestPath(c) == "/messages");
    auto h = requestHeaders(c);
    CHECK(h.size() == 3 && h[0] == "x-api-key: sk-ant-x");

    // Another Claude-style server: no Anthropic-only extras.
    c.id = "custom-anthropic";
    c.fallbacks = false;
    c.key.clear();
    body = anthropicRequest(c, "sys", msgs);
    CHECK(!body.has("fallbacks") && !body.has("output_config") && !body["tools"][0].has("strict"));
    CHECK(requestHeaders(c).size() == 1);

    Reply r = readAnthropic(parsed(R"({"stop_reason":"tool_use","content":[
        {"type":"thinking","thinking":"","signature":"s"},
        {"type":"text","text":"  Checking. "},
        {"type":"tool_use","id":"toolu_1","name":"get_weather","input":{}}]})"));
    CHECK(r.text == "Checking." && r.calls.size() == 1 && r.calls[0].id == "toolu_1" && !r.refused);
    CHECK(r.message["content"].size() == 3);   // thinking kept, unchanged
    Json res = anthropicResults(r.calls, {ToolOutput{"Sunny", false}});
    CHECK(res["role"].str() == "user" && res["content"][0]["tool_use_id"].str() == "toolu_1" && !res["content"][0].has("is_error"));
    res = anthropicResults(r.calls, {ToolOutput{"no", true}});
    CHECK(res["content"][0]["is_error"].boolean());

    CHECK(readAnthropic(parsed(R"({"stop_reason":"refusal","content":[]})")).refused);
    CHECK(readAnthropic(parsed(R"({"stop_reason":"max_tokens","content":[{"type":"text","text":"x"}]})")).cut_off);
    CHECK(!readAnthropic(parsed(R"({"type":"error"})")).error.empty());
}

static void openai() {
    ServerConfig c;
    c.id = "openai";
    c.protocol = Protocol::OpenAi;
    c.model = "m";
    c.key = "sk-x";
    Json msgs = parsed(R"([{"role":"user","content":"hi"}])");
    Json body = openAiRequest(c, "sys", msgs, true);
    CHECK(body["messages"].size() == 2 && body["messages"][0]["role"].str() == "system");
    CHECK(body["tools"][0]["type"].str() == "function" && body["tools"][0]["function"]["parameters"].isObject());
    CHECK(!openAiRequest(c, "sys", msgs, false).has("tools"));
    CHECK(requestPath(c) == "/chat/completions");
    CHECK(requestHeaders(c).size() == 1 && requestHeaders(c)[0] == "authorization: Bearer sk-x");
    c.key.clear();
    CHECK(requestHeaders(c).empty());   // a local server

    // Arguments as a string (OpenAI, Gemini), as an object (Ollama), missing ids, bad JSON.
    Reply r = readOpenAi(parsed(R"({"choices":[{"finish_reason":"tool_calls","message":{"role":"assistant","content":null,
        "tool_calls":[{"id":"call_a","type":"function","function":{"name":"create_note","arguments":"{\"title\":\"t\",\"body\":\"b\"}"}},
                      {"type":"function","function":{"name":"get_weather","arguments":{}}},
                      {"id":"call_c","type":"function","function":{"name":"search_notes","arguments":"{oops"}}]}}]})"));
    CHECK(r.calls.size() == 3);
    CHECK(r.calls[0].input["title"].str() == "t" && r.calls[0].bad_input.empty());
    CHECK(r.calls[1].id == "call_2" && r.calls[1].input.isObject());
    CHECK(!r.calls[2].bad_input.empty());
    CHECK(r.message["content"].isNull() && r.message["tool_calls"].size() == 3);
    CHECK(r.message["tool_calls"][1]["id"].str() == "call_2" && r.message["tool_calls"][1]["function"]["arguments"].str() == "{}");
    auto results = openAiResults(r.calls, {ToolOutput{"ok", false}, ToolOutput{"Sunny", false}, ToolOutput{"bad", true}});
    CHECK(results.size() == 3 && results[1]["role"].str() == "tool" && results[1]["tool_call_id"].str() == "call_2");
    CHECK(results[2]["content"].str() == "Error: bad");

    Reply plain = readOpenAi(parsed(R"({"choices":[{"finish_reason":"stop","message":{"role":"assistant","content":" Hello! "}}]})"));
    CHECK(plain.text == "Hello!" && plain.calls.empty() && plain.message["content"].str() == "Hello!" && !plain.message.has("tool_calls"));
    CHECK(readOpenAi(parsed(R"({"choices":[{"finish_reason":"length","message":{"content":"x"}}]})")).cut_off);
    CHECK(readOpenAi(parsed(R"({"choices":[{"finish_reason":"content_filter","message":{"content":""}}]})")).refused);
    CHECK(readOpenAi(parsed(R"({"choices":[{"message":{"content":[{"type":"text","text":"a"},{"type":"text","text":"b"}]}}]})")).text == "ab");
    CHECK(!readOpenAi(parsed(R"({"error":{"message":"no"}})")).error.empty());
}

// Feeds a stream in small pieces, as a network would (cut mid-line, mid-event).
static StreamReader streamed(Protocol p, const std::string& wire, std::string& words, size_t piece = 7) {
    StreamReader s(p, [&words](const std::string& w) { words += w; });
    for (size_t i = 0; i < wire.size(); i += piece) s.feed(std::string_view(wire).substr(i, piece));
    s.finish();
    return s;
}

static void warmup() {
    ServerConfig c;
    c.id = "llamacpp";
    c.protocol = Protocol::OpenAi;
    c.model = "m";
    std::string why;
    CHECK(parseUrl("http://localhost:8080/v1", c.url, why));
    Json w, q;
    CHECK(Json::parse(localWarmup(c), w));
    CHECK(w["max_tokens"].num() == 1 && !w.has("stream") && w["messages"].size() == 2);
    // The same start as a real question's request: the instructions and the tools.
    q = openAiRequest(c, "x", parsed(R"([{"role":"user","content":"What's on today?"}])"), true);
    CHECK(w["tools"].dump() == q["tools"].dump() && w["messages"][0]["role"].str() == "system");
    CHECK(parseUrl("http://127.0.0.1:8080/v1", c.url, why) && !localWarmup(c).empty());
    CHECK(parseUrl("http://192.168.1.20:11434/v1", c.url, why) && localWarmup(c).empty());   // another PC
    CHECK(parseUrl("https://api.openai.com/v1", c.url, why) && localWarmup(c).empty());
    c.protocol = Protocol::Anthropic;
    CHECK(parseUrl("http://localhost:8080/v1", c.url, why) && localWarmup(c).empty());
}

static void streams() {
    // Claude: thinking, words, then a tool asked for with its input in pieces.
    std::string words;
    StreamReader s = streamed(Protocol::Anthropic,
        "event: message_start\r\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"role\":\"assistant\",\"content\":[]}}\r\n\r\n"
        ": keep-alive\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"\"}}\n\n"
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"sig\"}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"Let me \"}}\n\n"
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"check.\"}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"create_note\",\"input\":{}}}\n\n"
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"title\\\": \\\"Sh\"}}\n\n"
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"op\\\"}\"}}\n\n"
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":2}\n\n"
        "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\",\"stop_details\":null}}\n\n"
        "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n", words);
    CHECK(s.streamed() && s.error().empty() && words == "Let me check.");
    Reply r = readAnthropic(s.response());
    CHECK(r.error.empty() && r.text == "Let me check." && r.calls.size() == 1);
    CHECK(r.calls[0].id == "toolu_1" && r.calls[0].input["title"].str() == "Shop");
    CHECK(r.message["content"].size() == 3 && r.message["content"][0]["signature"].str() == "sig");
    CHECK(r.message["content"][2]["input"]["title"].str() == "Shop");

    // A fallback model took over partway: the words stay, the tool asked for before
    // the switch isn't used and doesn't go back, nor does the thinking.
    words.clear();
    s = streamed(Protocol::Anthropic,
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"role\":\"assistant\",\"content\":[]}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"a\"}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"text\",\"text\":\"Part \"}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_old\",\"name\":\"get_weather\",\"input\":{}}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":3,\"content_block\":{\"type\":\"fallback\",\"model\":\"claude-opus-4-8\"}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":4,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":4,\"delta\":{\"type\":\"text_delta\",\"text\":\"one.\"}}\n\n"
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":5,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_new\",\"name\":\"get_current_time\",\"input\":{}}}\n\n"
        "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n", words, 13);
    r = readAnthropic(s.response());
    CHECK(r.text == "Part one." && r.calls.size() == 1 && r.calls[0].id == "toolu_new" && r.calls[0].input.isObject());
    CHECK(r.message["content"].size() == 4 && r.message["content"][0]["text"].str() == "Part " &&
          r.message["content"][1]["type"].str() == "fallback" && r.message["content"][3]["id"].str() == "toolu_new");

    // An error in the stream (the server overloaded partway), and an answer sent whole.
    words.clear();
    s = streamed(Protocol::Anthropic, "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\",\"message\":\"Overloaded\"}}\n\n", words);
    CHECK(s.error() == "Overloaded");
    s = streamed(Protocol::Anthropic, R"({"stop_reason":"end_turn","content":[{"type":"text","text":"hi"}]})", words);
    CHECK(!s.streamed() && words.empty());

    // Chat completions: words, then two calls numbered and in pieces (llama.cpp, OpenAI).
    words.clear();
    s = streamed(Protocol::OpenAi,
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\",\"content\":\"\"}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\" Hello\"}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\" there.\"}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_a\",\"type\":\"function\",\"function\":{\"name\":\"create_note\",\"arguments\":\"\"}}]}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"{\\\"title\\\":\"}}]}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"\\\"t\\\"}\"}}]}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":1,\"id\":\"call_b\",\"type\":\"function\",\"function\":{\"name\":\"get_current_time\",\"arguments\":\"{}\"}}]}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
        "data: {\"choices\":[],\"usage\":{\"total_tokens\":9}}\n\n"
        "data: [DONE]\n\n", words, 5);
    CHECK(s.streamed() && words == " Hello there.");
    r = readOpenAi(s.response());
    CHECK(r.text == "Hello there." && r.calls.size() == 2 && r.calls[0].id == "call_a" && r.calls[0].input["title"].str() == "t");
    CHECK(r.calls[1].name == "get_current_time" && r.message["tool_calls"].size() == 2);

    // Unnumbered calls, each sent whole, arguments as an object (Ollama); the end of the
    // stream without a closing blank line.
    words.clear();
    s = streamed(Protocol::OpenAi,
        "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"id\":\"c1\",\"function\":{\"name\":\"get_weather\",\"arguments\":{}}}]}}]}\n\n"
        "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"id\":\"c2\",\"function\":{\"name\":\"search_notes\",\"arguments\":{\"query\":\"x\"}}}]},\"finish_reason\":\"tool_calls\"}]}", words);
    r = readOpenAi(s.response());
    CHECK(r.calls.size() == 2 && r.calls[0].id == "c1" && r.calls[1].input["query"].str() == "x");

    s = streamed(Protocol::OpenAi, "data: {\"error\":{\"message\":\"model not loaded\"}}\n\n", words);
    CHECK(s.error() == "model not loaded");
    words.clear();
    s = streamed(Protocol::OpenAi, R"({"choices":[{"finish_reason":"stop","message":{"content":"whole"}}]})", words);
    CHECK(!s.streamed() && words.empty());   // sent whole: read as before
}

int main() {
    addresses();
    settings();
    anthropic();
    openai();
    streams();
    warmup();
    if (g_failed) { std::fprintf(stderr, "%d failed\n", g_failed); return 1; }
    std::puts("chat: all passed");
    return 0;
}
