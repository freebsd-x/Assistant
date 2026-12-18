// Checks the JSON helper on the shapes the Claude API sends and expects.
#include "../src/json.h"

#include <cstdio>
#include <string>

using assistant::Json;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

int main() {
    // A response with text, a tool call, unicode and escapes.
    const std::string resp = R"({"id":"msg_1","type":"message","role":"assistant",
      "content":[{"type":"thinking","thinking":"","signature":"abc"},
                 {"type":"text","text":"Hi \"there\"\n\u00e9\ud83d\ude00"},
                 {"type":"tool_use","id":"toolu_1","name":"create_note","input":{"title":"t","body":"b"}}],
      "stop_reason":"tool_use","usage":{"input_tokens":12,"output_tokens":3.5e1}})";
    Json j;
    CHECK(Json::parse(resp, j));
    CHECK(j["stop_reason"].str() == "tool_use");
    CHECK(j["content"].size() == 3);
    CHECK(j["content"][1]["text"].str() == "Hi \"there\"\n\xc3\xa9\xf0\x9f\x98\x80");
    CHECK(j["content"][2]["input"]["title"].str() == "t");
    CHECK(j["usage"]["output_tokens"].num() == 35);
    CHECK(j["missing"]["deeper"].isNull());

    // Round trip keeps key order and content byte for byte.
    Json again;
    CHECK(Json::parse(j.dump(), again));
    CHECK(again.dump() == j.dump());
    CHECK(j["content"][0].dump() == R"({"type":"thinking","thinking":"","signature":"abc"})");

    // Building a request.
    Json body = Json::object();
    body.set("model", "claude-opus-5-5");
    body.set("max_tokens", 16000);
    body.set("strict", true);
    Json msgs = Json::array();
    Json m = Json::object();
    m.set("role", "user");
    m.set("content", "tab\there \x01");
    msgs.push(m);
    body.set("messages", msgs);
    CHECK(body.dump() == R"({"model":"claude-opus-5-5","max_tokens":16000,"strict":true,"messages":[{"role":"user","content":"tab\there \u0001"}]})");

    // Malformed input is refused.
    for (const char* bad : {"", "{", "[1,]", "{\"a\":}", "\"unterminated", "{\"a\":1} x", "\"\\ud800\"", "tru", "\"\x01\""}) {
        Json out;
        CHECK(!Json::parse(bad, out));
    }
    // Deep nesting doesn't blow the stack.
    std::string deep(100000, '[');
    Json out;
    CHECK(!Json::parse(deep, out));

    if (g_failed) { std::fprintf(stderr, "%d failed\n", g_failed); return 1; }
    std::puts("json: all passed");
    return 0;
}
