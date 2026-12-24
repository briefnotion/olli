# AI backends - Ollama (default) or Google Gemini

olli can be answered by a local Ollama model (the default, fully offline) or by
Google's Gemini API. A setting picks which one it starts on; you can switch while
it runs, and a failing Gemini falls back to Ollama.

## Choosing one

In the profile's `settings.json` (`~/olli_files_<profile>/settings.json`):

```json
{
    "ai_backend": "ollama"
}
```

| value | what answers | needs |
|---|---|---|
| `"ollama"` (default, and what a missing key means) | a local Ollama server, model `qwen3:8b` | Ollama running |
| `"gemini"` | Google's Gemini API, model `gemini-3.5-flash-lite` | a Gemini API key and internet |

An unrecognised value prints a warning and falls back to `ollama`. olli rewrites
`settings.json` when it exits, so **edit it while olli is stopped** or the edit is
overwritten. A change to the setting needs a restart.

### Gemini setup

1. Make an API key in Google AI Studio (aistudio.google.com) and make sure the
   Generative Language API is enabled for its project.
2. Save it, for you only, in the profile folder - never in the repo: in `~/olli_files_<profile>/settings.json` as
   `"keys": { "gemini": "..." }` (an older `gemini_key.txt`, one line, still works if the settings file has no key), or set
   `GEMINI_API_KEY`.
3. Set `"ai_backend": "gemini"` and start olli.

The main chat, sidetrack's review/consolidation passes and background task or
delegate instances all use the backend the main chat is on, including after a
switch. Subcon is a separate program with its
own Ollama client and is **not** affected.

### What leaves your machine with Gemini

Everything the model sees: the persona, the whole conversation history, tool
definitions and tool results (light names and states, presence, clock, notes and
RAG excerpts, web results). The Hue bridge address and key, and the SerpAPI key,
are used only inside their tools and are not put in the conversation. Only the
Gemini key itself goes to Google, as a request header. **On Google's free tier,
your prompts may be used to improve their products.** With `ollama`, nothing
leaves the machine except optional web searches and calls to your own Hue bridge.

## Switching while running

Ask olli to switch ("switch to the local model", "switch to Gemini"). The model
calls the built-in `set_ai_backend` tool (`"ollama"` or `"gemini"`), and the new
one answers from the next request, starting with the confirmation. The history
carries over: it is the same history, and each backend only translates it.

- A switch **lasts until olli restarts**; `settings.json` is not changed.
- Only the main conversation can switch. Second-guess and task copies have tools
  too and are refused.
- A switch to Gemini is refused if there is no API key.
- The tool call goes through the model you are on, so a model that is down
  cannot be asked to switch. For Gemini that is what failover is for.

## Failover (Gemini to Ollama)

If a Gemini request comes back with nothing at all (no text, no thinking, no tool
call) and you did not interrupt it, olli runs the same request on Ollama and
**stays on Ollama** until you switch back or restart. It does not retry Gemini on
later messages.

- The system box shows the error, then `[Switch] Gemini failed - now using the
  local model.` For the main chat both are also spoken ("SYSTEM ERROR: ...",
  "Switching to the local model.").
- Gemini's retries run first (see below), so expect a delay. A new message during
  them cancels the request, and then there is no failover that time.
- A half-delivered reply is not redone, so text is not repeated and a tool is not
  run twice.
- **There is no failover from Ollama to Gemini**: it would send the conversation
  to Google without you choosing to.
- Background passes fail over on their own, silently as far as speech goes.

## Asking what is running

Ask olli ("what model are you on?"). A model cannot tell this by itself, so it
calls the built-in `get_ai_status` tool, which reports from olli's own code:

- the backend and model answering now, and the one olli started on;
- whether this conversation has failed over since olli started, and when;
- failed Gemini and Ollama requests since startup, background passes included;
- on Ollama, how much of the model is on the graphics card (from `/api/ps`;
  0% means it is running slowly on the processor).

The answer is meant to be a sentence or two, with problems mentioned only if there
are any. Not reported: **why** a failover happened (see the system box or the debug
log), and **how much Gemini quota is left** - we found no way to ask the API for
it. Your live numbers are on Google's AI Studio rate limit page.

## Errors

A failed request is shown in the system message box and written to
`debug_full_history.txt`; for the main chat it is also spoken. While Gemini is
retrying, the box says `[Gemini] Request failed, retrying...`. Passes whose
message boxes are never displayed (consolidation, "about the user") leave their
errors in the debug log only.

## How it is built

```
ai_systems.h        shared data types: ToolCall, Message, Confidence, ChatResult, ...
ai_root.h/.cpp      ai_root: the one chat class - history, tool dispatch, result claiming,
                    saving/loading, threads, send(), use_backend(), failover
ollama_system.cpp   ai_root::ollama_generate(): Ollama's /api/chat (NDJSON stream,
                    logprobs, keep_alive, format)
gemini_system.cpp   ai_root::gemini_generate(): Gemini's streamGenerateContent
                    (SSE over libcurl)
ai_factory.h/.cpp   make_ai_system("ollama" | "gemini") -> the main chat, set up
```

`PROPS.backend` is looked at on **every request**, so changing it takes effect on
the next one. `ai_root::send()` is the same for both: shared head (reset state,
record the user's message), then `backend_generate()`, which calls one of the two
functions above (and handles failover), then the shared tail (record the reply,
confidence, yes/no/maybe answer, debug log). `use_backend()` sets `PROPS.backend`
and the matching model name; use it rather than setting the fields by hand.

Every history message carries a `timestamp` (Unix time, 0 for history saved before
it existed). It is stored only: neither backend sends it to the model.

### Adding another backend (OpenAI, Claude, ...)

1. Add `<name>_system.cpp` with `ai_root::<name>_generate()`: build your API's
   request from `history` (under `history_mutex`) and the tool defs, make the call,
   stream text into `comms.INPUT_FROM_LLM` / thinking into
   `comms.INPUT_FROM_THINKING` while `PROPS.stream_output` / `stream_thinking`
   allow it, poll `status.interrupt_signal`, fill `last_received.tool_calls` /
   `.complete` (and `.response_tokens` if the API has token probabilities), and
   return the full reply and thinking text. The full contract is the comment above
   `backend_generate()` in `ai_root.h`.
2. Declare it in `ai_root.h` and add the file to `source/CMakeLists.txt`.
3. Add a branch to `backend_generate()` and `use_backend()` in `ai_root.cpp`, the
   name to `make_ai_system()` in `ai_factory.cpp`, and to `set_ai_backend`
   (`tools.cpp`).

A backend function must not contain history, consolidation, tool-dispatch or
result-claiming code. If it starts to, that code belongs in `ai_root.cpp`.
`ToolCall::signature` is opaque, backend-owned data that is saved in history and
echoed back unchanged (Gemini uses it for its `thoughtSignature`).

## How Ollama behaviour maps to Gemini

| olli / Ollama | Gemini |
|---|---|
| protected `system` messages (persona, review instructions) | `systemInstruction` |
| other `system` messages (DIRECTOR_NOTE, summaries) | `user` turns (no mid-conversation system role) |
| `assistant` / `user` | `model` / `user`; neighbouring same-role turns are merged |
| tool call + its `tool` result | `functionCall` in a model turn, `functionResponse` in the very next user turn. A call with no result yet is still sent with a placeholder answer ("no result has come back for this call yet - do not request it again"); a result whose call is gone is sent as text |
| tool schemas | `functionDeclarations`, only Gemini's schema subset; a tool with no parameters omits `parameters` |
| `think` on / off | `includeThoughts` / `thinkingLevel: minimal` |
| `response_format` (yes/no/maybe, DONE check) | `responseMimeType` + `responseSchema`; tools left out of those calls |
| streamed `thinking` / `content` | parts flagged `thought: true` / ordinary text parts |
| `num_ctx`, `repeat_penalty`, `keep_alive`, host/port | not used |
| logprobs / confidence | not available, so `Confidence` stays empty |
| a call to a tool that is no longer registered (it stopped, or the model invented the name) | Ollama drops it and returns an empty reply - `ollama_system.cpp` recovers the call from the raw tokens and hands it on; Gemini passes it on itself. Either way `tool_worker.cpp` answers it with a "not available" error within 3 s, so the model can explain (see TODO.md, 2026-11-20 night) |

**Thought signatures.** Gemini 3 returns an opaque `thoughtSignature` with every tool
call and answers HTTP 400 if the call is sent back without it. It is kept on
`ToolCall::signature`, saved in `history.json` (only when set), and echoed back. A call
that never had one (old history, system-injected) gets Google's documented placeholder
`skip_thought_signature_validator`.

## Limits and known issues

- **One fixed model, `gemini-3.5-flash-lite`**, set in `ai_root::use_backend()`.
  Free-tier quotas (Cloud console, 2026-11-06): the full flash models allow 5 requests a
  minute and only **20 a day**; lite allows **15 a minute** and 500 a day. olli makes 2-3
  calls per message, so use lite. Model names change (`gemini-2.5-flash` was already closed
  to new accounts); edit `use_backend()` when Google moves on.
- **Retries:** HTTP 429/500/503 and network errors are retried on the same model after 3 s,
  8 s and 15 s, only while nothing has been shown yet.
- **Streaming is choppier** than Ollama's: sentence-sized chunks, not word by word.
- **Second-guess loops on Gemini lite (open, deliberately left as is).** Seen live on `ron`
  (2026-11-07): the review said "needs correction" for 23 of 43 replies, mostly false alarms;
  the follow-up pass answers by calling a harmless tool (`get_clock_time`); that result
  triggers another review, and so on up to the chain limit (10). One question caused 7
  reviews in 20 seconds, which exhausts the 15 requests/minute free limit (HTTP 429) and
  sometimes leaks "(Took action on review: get_clock_time.)" into a reply. Options if it needs
  fixing: a setting that turns second-guess off for Gemini, don't re-review a follow-up that
  only ran a read-only tool, or a stricter review question. Not seen with Ollama.
- Settings fields that only apply to Ollama (`host`, `port`, `num_ctx`, `keep_alive_seconds`,
  `repeat_penalty`) still live in the shared `AI_PROPERTIES` and are ignored by
  Gemini.

## Tested

- 2026-11-07, `ollama` on a scratch profile: streamed reply with confidence line, structured
  second-guess, built-in tool call, clean exit.
- 2026-11-07, `gemini` on a scratch profile and on `ron`: chat, clock/presence/Hue/RAG/subcon
  tools, structured second-guess, a `consult_expert` delegation (background instance via
  `make_sibling()`), clean exit, no crashes.
- 2026-12-05, switching: live on `ron`, Gemini -> Ollama -> Gemini, with the later model
  building on the earlier one's reply.
- 2026-12-05, failover: only with Gemini unusable for lack of a key (test program);
  **not** against a real 503 or network outage.
- 2026-12-05, `get_ai_status`: live on `ron` on Gemini; on Ollama with a test
  program, including a simulated failover and Ollama unreachable. Not tried by
  voice.
- Not tested: a task-runner or delegation script on the Ollama backend after the split;
  interrupting mid-reply on Gemini; consolidation on Gemini with a long history.
