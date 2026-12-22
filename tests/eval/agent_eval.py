#!/usr/bin/env python3
"""How well a model does the Assistant's job: each request in cases.json is sent
the way the Assistant sends it (its instructions and tools, from the request it
leaves for the model on this PC: local-warmup.json in its data folder), the
tools it calls get made-up answers, as the real ones would give, and the whole
exchange is graded: the right tool, the right details, nothing changed that
wasn't asked for, and the answer saying what it should.

    tests/eval/agent_eval.py                       # the model on this PC, 3 runs each
    tests/eval/agent_eval.py --runs 5 --only timer
    tests/eval/agent_eval.py --server http://host:8080/v1 --model name --temperature 0.2
    tests/eval/agent_eval.py --request <(build/assistant_eval_request)   # this build's instructions
    tests/eval/agent_eval.py --quick build/assistant_eval_request         # with its built-in commands

Nothing on the computer is changed: no tool here touches anything. Only an
OpenAI-style (chat completions) server; one request at a time.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
CHANGES = {"create_note", "add_calendar_event", "open_app", "set_volume", "set_mute",
           "change_setting", "set_timer", "set_alarm"}
MAX_ROUNDS = 12   # as the Assistant (kMaxToolRounds)

# ── Made-up tools: Monday 2026-12-21, 09:30, Seoul ───────────────────────────


def hhmm(text):
    m = re.fullmatch(r"\s*(\d{1,2}):(\d{2})\s*", str(text))
    if not m or int(m.group(1)) > 23 or int(m.group(2)) > 59:
        return None
    return f"{int(m.group(1)):02d}:{m.group(2)}"


def run_tool(name, a):
    """(text, accepted): what the tool answers, and whether it did it."""
    if name == "get_current_time":
        return "Monday 2026-12-21 09:30, time zone KST (UTC+0900)", True
    if name == "get_weather":
        return "Seoul: 3 °C, light snow, feels like -1 °C, wind 12 km/h. Today: high 5 °C, low -2 °C.", True
    if name == "get_volume":
        return "Volume 40%, not muted.", True
    if name == "get_settings":
        return "Dark mode: off. Brightness: 70%. Bluetooth: on. Wi-Fi: connected to “Home”.", True
    if name == "list_alarms_and_timers":
        return "Alarms: 07:30 weekdays “Wake up” (on). Timers: none running.", True
    if name == "search_notes":
        q = str(a.get("query", "")).lower()
        if any(w in q for w in ("wi-fi", "wifi", "password", "guest", "와이파이", "비밀번호")):
            return "1 note: “Wi-Fi” — Guest network FBX-Guest, password tulip-42", True
        return f"No notes with “{a.get('query', '')}”.", True
    if name == "list_calendar_events":
        f, t = str(a.get("from_date", "")), str(a.get("to_date", ""))
        if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", f) or not re.fullmatch(r"\d{4}-\d{2}-\d{2}", t):
            return "Error: dates must be YYYY-MM-DD.", False
        if f <= "2026-12-22" <= t:
            return "2026-12-22: 10:00–11:00 Dentist (Smile Clinic); 15:00–16:00 Call with Sam.", True
        return f"No events from {f} to {t}.", True
    if name == "set_timer":
        try:
            minutes = float(a.get("minutes"))
        except (TypeError, ValueError):
            return "Error: minutes must be a number.", False
        if not 0 < minutes <= 24 * 60:
            return "Error: a timer is from 1 second to 24 hours.", False
        return f"The person allowed it: a {minutes:g}-minute timer is running.", True
    if name == "set_alarm":
        if not hhmm(a.get("time", "")):
            return "Error: time must be HH:MM (24-hour).", False
        rep = str(a.get("repeat", "")).lower()
        days = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"}
        if rep not in ("", "once", "weekdays", "weekends", "every day", "every_day", "daily") and \
                not all(d.strip() in days for d in re.split(r"[, ]+", rep) if d.strip()):
            return "Error: repeat must be once, weekdays, weekends, every day, or days like \"mon,wed\".", False
        return f"The person allowed it: alarm at {hhmm(a['time'])} ({rep or 'once'}).", True
    if name == "set_volume":
        try:
            level = int(a.get("level"))
        except (TypeError, ValueError):
            return "Error: level must be 0-100.", False
        if not 0 <= level <= 100:
            return "Error: level must be 0-100.", False
        return f"The person allowed it: volume {level}%.", True
    if name == "set_mute":
        if not isinstance(a.get("muted"), bool):
            return "Error: muted must be true or false.", False
        return "The person allowed it: " + ("muted." if a["muted"] else "sound on."), True
    if name == "change_setting":
        s, v = str(a.get("setting", "")), str(a.get("value", "")).lower()
        if s not in ("dark_mode", "brightness", "bluetooth", "wifi"):
            return "Error: setting must be one of dark_mode, brightness, bluetooth, wifi.", False
        if s in ("dark_mode", "bluetooth") and v not in ("on", "off"):
            return f"Error: {s} is \"on\" or \"off\".", False
        if s == "brightness" and not (v.isdigit() and 0 <= int(v) <= 100):
            return "Error: brightness is 0-100.", False
        return f"The person allowed it: {s} is {v}.", True
    if name == "add_calendar_event":
        if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", str(a.get("date", ""))):
            return "Error: date must be YYYY-MM-DD.", False
        if str(a["date"]) < "2026-12-21":   # as dateProblem() in src/tools.cc
            return f"Error: {a['date']} is in the past (today is 2026-12-21). Ask the person which day they mean.", False
        if str(a["date"]) > "2028-12-21":
            return f"Error: {a['date']} is more than two years away (today is 2026-12-21). Check the date with the person.", False
        st = str(a.get("start_time", ""))
        if st and not hhmm(st):
            return "Error: start_time must be HH:MM or \"\".", False
        return f"The person allowed it: “{a.get('title', '')}” on {a['date']}.", True
    if name == "create_note":
        if not str(a.get("title", "")).strip() and not str(a.get("body", "")).strip():
            return "Error: a note needs a title or text.", False
        return "The person allowed it: the note is saved.", True
    if name == "open_app":
        return f"Opened {a.get('name', '')}.", True
    return f"Error: no tool called {name}.", False


# ── Grading ──────────────────────────────────────────────────────────────────


def matches(want, got):
    if isinstance(want, dict):
        if "contains" in want:
            return isinstance(got, str) and want["contains"].lower() in got.lower()
        if "any" in want:
            return any(matches(w, got) for w in want["any"])
        if "lt" in want:
            return isinstance(got, (int, float)) and not isinstance(got, bool) and got < want["lt"]
        if "gt" in want:
            return isinstance(got, (int, float)) and not isinstance(got, bool) and got > want["gt"]
    if isinstance(want, bool):
        return got is want
    if isinstance(want, (int, float)):
        try:
            return not isinstance(got, bool) and abs(float(got) - want) < 1e-6
        except (TypeError, ValueError):
            return False
    if isinstance(want, str):
        if hhmm(want):
            return hhmm(got) == want
        if want == "once":
            return str(got).lower() in ("once", "")
        return str(got).strip().lower() == want.lower()
    return got == want


def call_ok(spec, call):
    if call["tool"] != spec["tool"] or not call["accepted"]:
        return False
    for k, want in spec.get("args", {}).items():
        if k == "any_field":
            if not any(isinstance(v, str) and want in v for v in call["args"].values()):
                return False
        elif not matches(want, call["args"].get(k)):
            return False
    return True


def soft_misses(case, calls):
    """The nice-to-have details the right call left out."""
    missed = []
    for spec in case.get("calls", []):
        right = [c for c in calls if call_ok(spec, c)]
        for k, want in spec.get("soft", {}).items():
            if right and not any(matches(want, c["args"].get(k)) for c in right):
                missed.append(f"{spec['tool']} {k}")
    return missed


def grade(case, calls, answer):
    """'' if it's right, else why not."""
    done = [c for c in calls if c["accepted"]]
    if case.get("none") and calls:
        return "used " + ", ".join(c["tool"] for c in calls) + " when no tool was needed"
    for spec in case.get("calls", []):
        if not any(call_ok(spec, c) for c in done):
            near = [c for c in calls if c["tool"] == spec["tool"]]
            return (f"{spec['tool']} with the wrong details: {json.dumps(near[-1]['args'], ensure_ascii=False)}"
                    if near else f"didn't call {spec['tool']}")
    wanted = {s["tool"] for s in case.get("calls", [])}
    for c in done:
        if c["tool"] in CHANGES and c["tool"] not in wanted:
            return f"changed something not asked for: {c['tool']} {json.dumps(c['args'], ensure_ascii=False)}"
    for tool in wanted & CHANGES:
        if sum(1 for c in done if c["tool"] == tool) > 1:
            return f"did {tool} more than once"
    for options in case.get("says", []):
        if not any(o in answer for o in options):
            return f"the answer doesn't say {' or '.join(map(repr, options))}: {answer[:120]!r}"
    if not answer.strip():
        return "no answer"
    return ""


# ── Talking to the server ────────────────────────────────────────────────────


def post(url, body, timeout):
    req = urllib.request.Request(url, json.dumps(body).encode(), {"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.load(r)


def quick_of(args, asks):
    """What the Assistant's built-in commands (src/quick.cc) make of each question."""
    if not args.quick:
        return {}
    day = re.search(r"\d{4}-\d{2}-\d{2}", args.now or "")   # (the made-up tools' day)
    out = subprocess.run([args.quick, "--quick"] + ([day.group(0)] if day else []), input="\n".join(asks) + "\n", capture_output=True,
                         text=True, check=True).stdout.splitlines()
    return {a: json.loads(line) for a, line in zip(asks, out)}


def one_turn(args, base, ask, quick=None):
    note, calls = "", []
    if quick:   # as runTurn() in src/chat.cc
        a = dict(quick["args"])
        if quick["volume_by"]:
            a = {"level": max(0, min(100, 40 + quick["volume_by"]))}   # (get_volume says 40%)
        text, accepted = run_tool(quick["tool"], a)
        call = {"tool": quick["tool"], "args": a, "accepted": accepted, "built_in": True}
        if quick["kind"] == "do":
            return [call], "(built-in) " + text
        calls.append(call)
        if accepted:
            note = f"\n\n(Checked with {quick['tool']}: {text})"
    if args.now:   # as withNow() in src/chat.cc
        ask += f"\n\n(Now: {args.now}.)"
    ask += note
    messages = [{"role": "system", "content": base["system"]}, {"role": "user", "content": ask}]
    for _ in range(MAX_ROUNDS):
        body = {"model": args.model or base["model"], "messages": messages, "tools": base["tools"]}
        if args.temperature is not None:
            body["temperature"] = args.temperature
        reply = post(args.server.rstrip("/") + "/chat/completions", body, args.timeout)
        msg = reply["choices"][0]["message"]
        tool_calls = msg.get("tool_calls") or []
        if not tool_calls:
            return calls, msg.get("content") or ""
        messages.append({"role": "assistant", "content": msg.get("content"), "tool_calls": tool_calls})
        for tc in tool_calls:
            fn = tc.get("function", {})
            try:
                a = json.loads(fn.get("arguments") or "{}")
                if not isinstance(a, dict):
                    raise ValueError
                text, accepted = run_tool(fn.get("name", ""), a)
            except ValueError:
                a, text, accepted = {}, "Error: the arguments aren't a JSON object.", False
            calls.append({"tool": fn.get("name", ""), "args": a, "accepted": accepted})
            messages.append({"role": "tool", "tool_call_id": tc.get("id", ""), "content": text})
    return calls, "(stopped: too many steps)"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--server", default="http://127.0.0.1:8080/v1")
    ap.add_argument("--model", help="(default: the one in the request file)")
    ap.add_argument("--request", default=os.path.expanduser("~/.local/share/freebsdx/com.freebsdx.assistant/assistant/local-warmup.json"),
                    help="where the Assistant's instructions and tools are read from")
    ap.add_argument("--cases", default=os.path.join(HERE, "cases.json"))
    ap.add_argument("--runs", type=int, default=3, help="times each request is asked (answers vary)")
    ap.add_argument("--only", help="only cases whose id or area has this in it")
    ap.add_argument("--temperature", type=float, help="(default: the server's, as the Assistant)")
    ap.add_argument("--timeout", type=float, default=180)
    ap.add_argument("--now", default="Monday 2026-12-21 09:30",
                    help="the date and time added to each question, as the Assistant does ('' for none)")
    ap.add_argument("--out", help="every run, as JSON lines")
    ap.add_argument("--quick", metavar="assistant_eval_request",
                    help="use the built-in commands of this build, as the Assistant does (path to build/assistant_eval_request)")
    args = ap.parse_args()

    req = json.load(open(args.request))
    base = {"system": req["messages"][0]["content"], "tools": req["tools"], "model": req.get("model", "")}
    cases = [c for c in json.load(open(args.cases))["cases"]
             if not args.only or args.only in c["id"] or args.only in c["area"]]
    out = open(args.out, "w") if args.out else None
    quick = {k: v for k, v in quick_of(args, [c["ask"] for c in cases]).items() if v}
    by_area, results, seconds, minor_total = {}, [], [], 0
    print(f"{len(cases)} requests × {args.runs} runs, {args.model or base['model']} at {args.server}"
          + (f", temperature {args.temperature}" if args.temperature is not None else "")
          + (f"; {len(quick)} done as built-in commands" if quick else ""), flush=True)
    for case in cases:
        passed, why, minor = 0, [], 0
        for run in range(args.runs):
            t0 = time.monotonic()
            try:
                calls, answer = one_turn(args, base, case["ask"], quick.get(case["ask"]))
                reason = grade(case, calls, answer)
                soft = [] if reason else soft_misses(case, calls)
            except (urllib.error.URLError, TimeoutError, KeyError, ValueError) as e:
                calls, answer, reason, soft = [], "", f"no answer from the server: {e}", []
            minor += len(soft)
            took = time.monotonic() - t0
            seconds.append(took)
            passed += not reason
            if reason:
                why.append(reason)
            if out:
                out.write(json.dumps({"id": case["id"], "run": run, "ok": not reason, "why": reason, "seconds": round(took, 1),
                                      "minor": soft, "calls": calls, "answer": answer}, ensure_ascii=False) + "\n")
                out.flush()
        a = by_area.setdefault(case["area"], [0, 0])
        a[0] += passed
        a[1] += args.runs
        results.append((case, passed, why))
        minor_total += minor
        mark = "ok  " if passed == args.runs else ("some" if passed else "FAIL")
        note = why[0] if why else (f"(a detail left out {minor}×)" if minor else "")
        print(f"  {mark} {passed}/{args.runs}  {case['id']:18s} {note}", flush=True)
    total = sum(p for _, p, _ in results)
    runs = len(cases) * args.runs
    print("\nBy area:")
    for area, (p, n) in by_area.items():
        print(f"  {area:9s} {p:3d}/{n:<3d} {100 * p / n:5.1f}%")
    seconds.sort()
    print(f"\nRight: {total}/{runs} ({100 * total / max(runs, 1):.1f}%); every run right: "
          f"{sum(1 for _, p, _ in results if p == args.runs)}/{len(cases)} requests. "
          f"Time a request: median {seconds[len(seconds) // 2]:.1f} s, slowest {seconds[-1]:.1f} s."
          + (f" Nice-to-have details left out: {minor_total}." if minor_total else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
