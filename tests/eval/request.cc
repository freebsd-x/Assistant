// What the Assistant sends the model on this PC before any question: its
// instructions and tools (the request it leaves in local-warmup.json), for
// tests/eval/agent_eval.py --request. Printed from this build, so the test set
// measures the code as it is. Usage: assistant_eval_request [model]
//
// With --quick, it reads questions (a line each) and writes, a line each, the
// built-in command each is (quick.h) as {"kind","tool","args","volume_by"}, or null.
// "--quick 2026-12-21": as if it were that day (09:30), for the days the calendar's are.
#include "../../src/chat.h"
#include "../../src/quick.h"
#include "../../src/servers.h"

#include <iostream>

#include <cstdio>
#include <ctime>

using namespace assistant;

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--quick") {
        std::time_t now = std::time(nullptr);
        struct tm t{};
        if (argc > 2 && std::sscanf(argv[2], "%d-%d-%d", &t.tm_year, &t.tm_mon, &t.tm_mday) == 3) {
            t.tm_year -= 1900;
            t.tm_mon -= 1;
            t.tm_hour = 9;
            t.tm_min = 30;
            t.tm_isdst = -1;
            now = std::mktime(&t);
        }
        for (std::string line; std::getline(std::cin, line);) {
            const auto q = quickCommand(line, now);
            if (!q) { std::puts("null"); continue; }
            Json j = Json::object();
            j.set("kind", q->kind == QuickCommand::Kind::Do ? "do" : "look");
            j.set("tool", q->tool);
            j.set("args", q->args);
            j.set("volume_by", q->volume_by);
            std::puts(j.dump().c_str());
        }
        return 0;
    }
    Settings s;
    s.server = "llamacpp";
    s.of("llamacpp").model = argc > 1 ? argv[1] : "qwen2.5-1.5b-instruct";   // its name on the server
    ServerConfig c;
    std::string why;
    if (!resolve(s, c, why)) {
        std::fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }
    std::puts(localWarmup(c).c_str());
    return 0;
}
