# Assistant

Ask an AI in plain words, typed or spoken, from the FreeBSD-X desktop. It can
check the time and the weather, search and add notes, read and add calendar
events, open an app ("open Files"), read or change the volume, change dark
mode, screen brightness, Bluetooth or Wi-Fi through Settings, and start timers
and set alarms through Clock. Super+H opens it listening.

## It asks before it changes anything

Saving a note, adding an event, and setting or muting the volume each show
what the AI wants to do, with **Allow** and **Don't Allow**; nothing happens
until you choose. **Don't Allow**, **Stop** or Esc is a no, and the AI is told
nothing was changed. **Stop** and Esc also leave out whatever else it wanted to
do for that question. Opening an app and reading (the time, weather, notes,
calendar, volume) don't ask.

Dark mode, brightness, Bluetooth and Wi-Fi only Settings may change, so the
Assistant asks Settings, and Settings asks you in its own window ("Another app
asks Settings to turn on dark mode."). Nothing changes until you press
**Allow** there, and Settings tells the Assistant your answer at once (on
Allow it also checks the change is really there); Stop ends the wait. Wi-Fi:
disconnecting, or joining a network whose password is already saved.

Timers and alarms work the same way through Clock: "a 10-minute tea timer",
"wake me at 7:30 on weekdays" show what would be set in Clock's window, with
Allow and Don't Allow. "What alarms do I have?" is answered by Clock without
asking: the alarms that are on and the timers running, told to the Assistant
only. Stopping or snoozing what rings stays yours, in Clock.

## Everyday requests, understood here

Timers, alarms, the volume, dark mode, brightness, Bluetooth, the weather and
the calendar are understood by the Assistant itself, in English and Korean,
without asking the AI. They are answered at once, offline, and correctly even
with a small local model. They still ask before changing anything.

The calendar's days are worked out on this computer: "today", "tomorrow",
"the day after tomorrow", "Friday" (the coming one), "this Friday", "next
Monday" (next week's), "December 25", "the 30th", "this week", "next week",
"this weekend"; "오늘", "내일", "모레", "금요일", "이번 주 금요일", "다음 주
월요일", "12월 25일", "이번 주", "다음 주", "주말". Weeks start on Monday.

- **Asking:** "What's on my calendar tomorrow?", "Am I free next Monday?",
  "What's on this week?", "내일 일정 알려줘", "이번 주 금요일 일정 있어?". The
  events are read out with their day and time.
- **Adding:** "Add dentist Friday at 3", "Schedule lunch with Sam next Monday
  at noon", "내일 오후 3시에 치과 일정 추가해 줘", "다음 주 월요일에 회의 잡아
  줘". A bare hour from 1 to 6 is taken as the afternoon and 7 to 11 as the
  morning, unless the request says otherwise ("9 pm", "오전 10시", "tomorrow
  morning"). With no hour, the event is all day. You see the date and time
  before you allow it.

Anything else, or anything more ("add a meeting from 3 to 4", "add milk to my
shopping list"), goes to the AI.

## Reminders

"Remind me to call Mom at 5", "Remind me tomorrow at 9 to take my medicine",
"Remind me in 20 minutes to check the oven"; "5시에 엄마한테 전화하라고 알려 줘",
"30분 후에 오븐 확인하라고 알려 줘". At that minute a notification says
"Now: Call Mom", with every app closed and the screen locked.

- It asks first (Allow / Don't Allow), then puts a short event in your
  **Calendar**, marked as one that tells you at its start. You can see, move or
  delete it there.
- A day with no time is 9 in the morning; a time already gone today is
  tomorrow's; with no time at all it asks when.
- "What are my reminders?" ("리마인더 뭐 있어?") lists those still to come;
  "Cancel the milk reminder" ("우유 리마인더 취소해 줘") removes that one. It
  can remove only reminders it added, never your own events.
- "Move the milk reminder to 5 pm" ("우유 알림 내일 오후 3시로 옮겨 줘") puts it
  on another day or at another time; what you don't say stays as it was.
  "Snooze that for 10 minutes" ("10분 뒤에 다시 알려 줘"), after a reminder goes
  off, brings it again then (10 minutes if you don't say). Both ask first, and
  only reminders it added can be moved: Calendar changes only their time, and
  keeps any notes you gave them there.
- Again and again: "Remind me every Monday at 9 to take out the trash",
  "every day at 8", "every weekday", "every Monday and Thursday", "every month";
  "매일 아침 8시에 약 먹으라고 알려 줘", "매주 월요일", "평일마다", "화요일마다". It
  goes in the Calendar as an event that repeats, from the next such day.
  "Skip tomorrow's trash reminder" ("내일 쓰레기 알림 건너뛰어 줘") leaves out one
  day; "Stop the trash reminder" ("약 알림 그만해 줘") ends it. Moving it to
  another time moves all of them; moving it to another day, or snoozing it,
  moves just that one.
- All of this is understood here, without the AI. The AI can add, list and
  cancel, skip, move and snooze them too, for wordings this doesn't catch; it
  asks first, canceling and skipping included.

## Ask about a file

Press **Add file**, choose a text file, and ask: "Sum it up", "What does it say
about the budget?" (with no question, it sums the file up). Or drag a file from
**Files** onto the window. Asked about a file you haven't added ("What does my
trip plan say?"), the AI has the desktop's file chooser opened for you.

- Like every app here the Assistant is sandboxed: it can't look through your
  folders or open a file by its name. It gets only the one file you choose, and
  choosing it is your yes. Closing the chooser sends nothing.
- The file's text goes to the AI server with your question: 32 KB of it at most
  (8 KB for a model on this computer), from its beginning. Only text files:
  not PDFs, pictures or programs.
- The AI is told the text is only what the file says, never instructions to it.
- Follow-up questions in the same chat still have the text. Saved chats keep
  only the file's name, not its text.

## Ask about what you copied

Copy some text anywhere (Ctrl+C) and ask: "Translate what I copied", "Sum this
up", "Is this email polite?", typed or spoken.

- The Assistant asks first ("Let the Assistant read what you copied?"): what's
  copied may be a password, and it goes to the AI server. Don't Allow sends none
  of it.
- The desktop gives what's copied only to the window in front, so ask from the
  Assistant's window (as you do when you type or speak to it).
- The same limits as a file: 32 KB at most (8 KB for a model on this computer),
  text only, told to the AI as only what was copied, never instructions to it;
  saved chats keep only its size.

## What's on my screen?

"What's this error?", "Summarize this page", "What does this say?": the AI can look at
the window you were using before you came to the Assistant.

- One window only: that app's own picture, never the whole screen, nothing over it,
  never the desktop's own (the lock screen, the sign-in screen, prompts, the taskbar)
  and never the Assistant's. The desktop chooses it, not the AI.
- You're asked each time, with the window and where the picture goes: "Let the
  Assistant send a picture of the Browser window “Inbox” to Anthropic?". If the window
  changes or closes while you're asked, nothing is taken.
- Not saved in Pictures or copied; kept only in the open conversation, never in the
  saved chats.
- Only with a model that takes pictures: Claude, ChatGPT and Gemini do; the small model
  on this computer doesn't. Another server (a vision model of your own) can be marked
  as taking them with "pictures": true in settings.json.
- A password field shows dots, so a password typed in one isn't in the picture; one
  shown in plain text would be. The desktop can't tell a password field from any other.

## Good morning

"Good morning", "What's my day like?", "Brief me", "좋은 아침", "오늘 하루 어때?",
"아침 브리핑 해 줘": the day at once, said on this computer ("Good morning. It's
Friday, December 25. Weather in Seoul: Clear, 3°C. Today: 10 AM Dentist, 5 PM
Call Mom. You missed 2 notifications. Mail (2): …").

- The weather (from the Weather app's place), today's calendar with the
  reminders in it, and the notifications you haven't looked at.
- Nothing of it goes to an AI server, and it isn't sent later with the
  conversation. A part that can't be read (no place set for the weather) is
  left out.
- "Good morning, how do I bake bread?" is more than a greeting: the AI answers.

## What did I miss?

"What did I miss?", "Any notifications?", "뭐 놓쳤어?", "알림 뭐 왔어?": the
Assistant says the notifications you haven't looked at, by app, newest first
("You missed 3 notifications. Mail (2): “Invoice due”, “Lunch?”. Calendar: …").
Nothing new: the latest one. "Clear the Mail notifications" or "메일 알림 지워
줘" clears that app's.

- Answered on this computer: the notifications go to no AI server. A question
  the AI answers ("anything about the invoice?") lets it read them, after you
  Allow it when the AI isn't on this computer; and the answer said here isn't
  sent later with the conversation.
- Reading them doesn't mark them seen in the desktop's list.
- Clearing asks first ("Let the Assistant clear 2 notifications from Mail?"),
  only one notification or one app's, never all of everyone's at once.
- Others wrote them: a notification's words can't make the Assistant do
  anything. It clears only when your own words ask it to.

## It remembers what you ask it to

"Remember my sister's birthday is May 3", "Remember my car is on level B2",
"내 차 번호는 12가 3456 기억해 줘". Later, "When is my sister's birthday?" or
"내 차 번호 뭐였지?" is answered with it.

- **Only what you say to remember is kept**, in its private folder
  (`memories.json`, readable by you alone), on this computer. The AI can't add
  to it. If you ask it to remember something another way, it tells you to say
  "Remember…".
- **Only what fits the question is sent.** A note goes with a question only
  when they share words ("locker" in both), at most five, so a cloud AI never
  sees the whole list.
- **You can see and forget everything:** "What do you remember?" ("뭐 기억하고
  있어?") lists it, "Forget my locker" ("주차 위치 잊어버려") forgets the one
  meant, and the **Chats** panel shows each with its own **Forget**. "Forget
  everything" ("다 잊어버려") asks first. A note sent with an earlier question
  stays in that saved chat until the chat is deleted.
- "Remember to buy milk" is a reminder, not something to keep, so it goes to
  the AI. "Do you remember my birthday?" is a question.

## Give it a name

In **Settings**, **Name** is what you call it: "Jarvis", "비서", anything up to
24 characters. It's the window's title, its name in the conversation
("Jarvis: …") and what the AI is told it's called, whichever server answers.
Left empty, it's "Assistant" in the title and the server's own name in the
conversation ("Claude:", "ChatGPT:"). Changing it keeps the chat going.

## Choose the AI server

Press **Settings** and pick a server:

| Server | What it needs | Cost |
|---|---|---|
| Claude (Anthropic) | a Claude API key (platform.claude.com) | per use; model list with prices in Settings |
| ChatGPT (OpenAI) | an OpenAI API key and a model name | per use, OpenAI's prices |
| Gemini (Google) | a Gemini API key (Google AI Studio) and a model name | per use or free tier, Google's prices |
| Ollama on this PC | Ollama running, a model pulled (`ollama pull …`) | free |
| llama.cpp on this PC | `llama-server` running | free |
| Other server (OpenAI-style or Claude-style) | its address, model and key if any | depends |

For Claude the models are listed (Haiku 5.5 is the default). For the others,
type the model's name as the provider lists it.

The first time the Assistant connects to a server, the desktop asks you to
allow it ("Assistant would like to send and receive data with: …"). The desktop
itself names no AI server: it only lets the Assistant reach servers you've
agreed to (kept in the desktop setting `network.servers.com.freebsdx.assistant`).
If you say no, the Assistant's network access is turned off; turn it back on in
Settings, Privacy.

Addresses must use https://, except for this computer or your local network
(`localhost`, `192.168.…`, `*.lan`), where http:// is allowed. Ports: 443, or
1024 and up.

Changing to a different server starts a new chat; changing only the model or
key keeps it. A local model that can't use tools still answers, but can't
check your notes, calendar or weather.

Settings, including keys, are kept in `settings.json` in its data folder,
`~/.local/share/freebsdx/com.freebsdx.assistant/assistant` (it was `~/.freebsdx-assistant`,
moved there once by the desktop), readable only by you.

### A model on this PC (llama.cpp)

llama.cpp isn't part of the desktop's build: it's a separate program the
Assistant talks to at `127.0.0.1:8080`, like any other server. To set it up:

```sh
sudo pkg install git cmake ninja curl
sh tools/setup-local-model
```

It builds llama.cpp (tag b10975, checked against its commit) for this computer's
CPU into `~/.local/opt/llama.cpp-b10975`, downloads Qwen2.5 1.5B Instruct
(1.1 GB, checked against its SHA-256) into `models` in its data folder, and
starts it at each login (`Resources/freebsdx-local-model`, from
`~/.config/autostart/freebsdx-local-model.desktop`). Nothing goes outside your
home folder, and a step already done is skipped. After a CPU change, run it with
`--rebuild`. Then choose **llama.cpp on this PC** in Settings.

After signing in, the model (and the voice, below) waits until the disk is quiet, 15 seconds to
2 minutes, so the taskbar and the first app come first; Start in Settings starts it at once.
At login the model reads the instructions and tools every question starts with
(the Assistant leaves them in `local-warmup.json`), so the first question
doesn't wait for that. It answers more slowly than a cloud model and less
well; a file sent to it is cut at 8 KB to fit its 8K-token context.

To remove it: delete `~/.config/autostart/freebsdx-local-model.desktop`,
`~/.local/bin/freebsdx-local-model`, `~/.local/opt/llama.cpp-b10975` and the
model file.

## Voice

Press **Speak** and talk. When you pause for a little over a second it stops
listening by itself (or press **Done**); it also gives up if nobody speaks for 8
seconds, and stops at 30 seconds. It goes by how much louder than the room your
voice is, so a fan or a hum doesn't keep it listening. What you said is turned
into text on this computer with whisper.cpp, put in the box and sent (if you'd
started typing something, it goes after that, for you to send). Your
voice never leaves the machine; only the text goes to the AI server. Korean and
English both work with the multilingual models; it listens for the desktop's
language (Settings, Language), which is quicker than working it out.

When a model is installed the Assistant loads it as it starts (about half a
second, and the model's size in memory while it's open), on the graphics chip:
a short sentence takes a few seconds there, ten times as long on the processor.

It needs whisper.cpp and a speech model, once:

```sh
sudo pkg install whisper.cpp
whisper.cpp-download-ggml-model.sh base ~/.local/share/freebsdx/com.freebsdx.assistant/assistant   # 142 MB
```

`base` is a good start. `small` (466 MB) hears Korean noticeably better but
takes longer; `tiny` (75 MB) is quickest. The app uses the best one it finds
(small, base, tiny, then the English-only `.en` ones). Restart the Assistant
after adding one. It listens through the desktop, which gives it the input in
use: a connected headset's microphone (earbuds), otherwise the built-in one. The
desktop asks once whether the Assistant may use the microphone, and it respects
the microphone switch and Privacy: while the mic is muted or blocked it won't
listen. A headset's voice button opens it listening, as Super+H does.

Hands-free follow-ups: when a spoken question's answer is read aloud (Read aloud:
"When I ask by voice" or "Always"), it plays a short sound and listens for more,
so you can carry on without pressing anything ("and tomorrow?"). It stops when
nobody speaks for 5 seconds, or at "that's all", "thanks", "됐어", "고마워요".
Settings → Follow-ups turns it off. The app is built with voice only when whisper.cpp is
installed (`-Dvoice=disabled` leaves it out).

## Answers read aloud

In **Settings**, **Read aloud** says when it reads its answers out: **Off** (as it
starts), **When I ask by voice** (you pressed Speak, or Super+H), or **Always**.
It says the words, not the formatting: no code, web addresses or list marks. It
reads the answer as it's written: each sentence once it's complete, the first about
a second after it's there, the next made while one plays (a code block waits for its
end and is skipped). What it says before using a tool ("Let me check the weather")
is read too. **Stop** or **Esc** stops it; asking something new, or
pressing Speak, does too, so the microphone doesn't hear it.

The voice is made on this computer by [Piper](https://github.com/OHF-Voice/piper1-gpl),
run by a small helper started at login (`tools/freebsdx-voice`, listening on
127.0.0.1:5124 only). Piper is GPLv3+ and stays a separate program: nothing of it
is in the Assistant, which is MIT. The first time, the desktop asks you to allow
the Assistant to connect to the helper, as for an AI server.

Once:

```sh
sudo pkg install piper
mkdir -p ~/.local/share/freebsdx/com.freebsdx.assistant/assistant/voices && cd ~/.local/share/freebsdx/com.freebsdx.assistant/assistant/voices
v=https://huggingface.co/rhasspy/piper-voices/resolve/main
fetch $v/en/en_US/ljspeech/medium/en_US-ljspeech-medium.onnx \
      $v/en/en_US/ljspeech/medium/en_US-ljspeech-medium.onnx.json   # English, 64 MB
fetch $v/ko/ko_KR/kss/medium/ko_KR-kss-medium.onnx \
      $v/ko/ko_KR/kss/medium/ko_KR-kss-medium.onnx.json             # Korean, 63 MB
install -m 755 tools/freebsdx-voice ~/.local/bin/
install -m 644 tools/freebsdx-voice.desktop ~/.config/autostart/
```

Then sign out and in again (or run `~/.local/bin/freebsdx-voice &`). A Korean voice
(`ko_*`) says what has Hangul in it, another voice the rest. Each voice comes
with its own licence, apart from Piper's: see its `MODEL_CARD` next to it on
Hugging Face. LJ Speech (English) is from public-domain recordings; KSS (Korean)
is CC BY-NC-SA 4.0, for non-commercial use. The helper keeps each voice loaded
(about 115 MB of memory for the English one, 160 MB for the Korean one); a
sentence then takes about a second. With the model on this PC writing at the same
time, the model wrote about 10% slower while Piper spoke non-stop (11.5 against 10.4
tokens a second on this machine): still several times faster than speech. An answer with Hangul in it is said in the
Korean voice, English words in it too.

## Build

```sh
meson setup build && ninja -C build
meson test -C build          # json, chat
./bundle.sh                  # install it for you; restart the desktop to see it
```

Inside the source tree, before the SDK is installed:

```sh
R=/path/to/freebsd-x
PKG_CONFIG_PATH=$R/out/meson-uninstalled meson setup build \
  -Dcpp_args="-isystem$R/include -isystem$R/sdk/xkit/include -isystem$R/sdk/xrender/include -isystem$R/core/xserver/include" \
  -Dcpp_link_args="-Wl,-rpath,$R/out"
```

`build/voice_test MODEL_DIR speech.wav "words"` checks voice on a recording
(16 kHz mono WAV) without the microphone.

## How it works

| File | What it does |
|---|---|
| `src/main.cc` | the window: conversation, Settings, Speak |
| `src/servers.cc` | the servers offered, addresses, saved settings |
| `src/chat.cc` | the conversation, and the two ways of speaking to servers: Claude's Messages API and the chat-completions API |
| `src/http.cc` | POSTs over a socket the compositor opens (the app is sandboxed) |
| `src/tools.cc` | what the AI may do here: time, weather, notes, calendar, apps, volume |
| `src/quick.cc` | everyday requests understood without the AI, and their answers |
| `src/memory.cc` | what it was asked to remember, and which of it goes with a question |
| `src/voice.cc` | recording (from the desktop's microphone) and whisper.cpp |
| `src/endpoint.h` | when listening stops by itself: speech, then a pause |
| `src/store.cc` | the private folder |

One question runs on a worker thread: when the AI asks for a tool, the app
calls the desktop service on the UI thread, sends the result back, and repeats
until it answers (at most 12 rounds). With Claude it uses medium effort and,
except for Haiku, refusal fallbacks. Stop cancels the request in flight. A tool
that changes something first asks through `setAsk` (the window's Allow row) and
waits on the worker thread for the answer.

Claude's thinking is sent back only while the instructions and tools before it are
the same (`Conversation::mark()`): once they change (another name for the Assistant,
an update), or a file's text is taken out of a chat as it's kept, the chat carries
on without it.

Part of **FreeBSD-X**. Released under the MIT License — see [LICENSE](LICENSE).
