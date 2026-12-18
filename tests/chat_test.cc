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

int main() {
    addresses();
    settings();
    anthropic();
    openai();
    if (g_failed) { std::fprintf(stderr, "%d failed\n", g_failed); return 1; }
    std::puts("chat: all passed");
    return 0;
}
