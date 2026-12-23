# Outside AI door (design) - 2026-12-23

**Status: stage 1 is built (`tools/outside_ai/`), tested against a stub olli, and tried on the real olli on 2026-12-23:
"blink the lights" made olli call `set_hue_light` itself, "say a random Shakespeare line" was quoted, and olli stayed
responsive (one short run). The `input` fallback and the `reply` message of stage 2 below are not built, and the fallback was not needed. A different answer-back, `POST /ask` with the tool `reply_to_outside` (see "Answer back without an olli change"), was added the same day.** Outside programs (Claude Code first) tell olli what they
want in plain words, through a small remote tool. Nothing bespoke on the wire: the tool forwards the
text, olli's own model decides what to do with it, using all its tools and the conversation.

## Stage 1: plain words in, nothing back (no olli change)

```
 outside program --HTTP, 127.0.0.1:47604--> tools/outside_ai --olli_link, :47601--> olli narrates / acts
```

A new remote tool, `tools/outside_ai/`, built from `tools/template/`. It dials olli like `hue` and
`mail`, and listens on its own loopback port for callers. The web interface is not used.

One call: `POST /say`, JSON `{"text": "blink the lights"}` (or the plain text as the body), header
`X-Olli-Key`; plus a read-only `GET /status`. The tool sends olli one message-only event:

```json
{"type": "event", "message": "Message from claude-code (a program, not the user): blink the lights", "origin_id": "no_origin_call"}
```

- No `action`, no tool names, no argument formats. (An event carrying both a message and an action hung
  the whole program in a live test, per a comment in `ai_root.cpp`; this sends only a message.)
- Answer to the caller: `{"ok": true, "queued": true}` - handed to olli, nothing more. Errors: `401`
  bad key, `413` text too long, `429` rate limit, `503` olli not connected.
- **The open question of stage 1 is reliability.** A narrated event is framed as "tell the user about
  this", so the model may comment ("Claude wants the lights blinked") instead of acting. The old timer
  design hit that, but it had lost its context by then; a fresh request has everything in front of it.
  This has to be tested on the real olli.

### The test that decides

Run the tool once against your olli (your go-ahead; port 47601 is fixed, so not on my scratch setup):

1. `olli_say "blink the lights"` - do the lights blink?
2. `olli_say "say a random Shakespeare line"` - does it quote one?
3. Does the program stay responsive afterwards (no freeze)?

If olli acts reliably, stage 1 is the finished design. If it only comments, use the fallback.

## Fallback: send it as a user turn (a small olli change)

One new link message, tool -> olli:

```json
{"type": "input", "from": "claude-code", "text": "blink the lights"}
```

Olli adds it to the conversation as a user turn labelled `[claude-code, a program, not Ron] ...`, so
the model treats it like a request, not a notification. Touches `remote_tools.cpp/.h` (read the
message), `tool_worker.cpp/.h` (queue it) and the chat input path in `io_worker.cpp` (same road as a
typed or web line), plus an opt-in list in the profile (`remote_input_allowed`, empty by default, so
no random tool can type into olli). About 60 to 100 lines. Exact functions are listed and approved
before any edit.

## Stage 2: olli answers back (a larger olli change)

A second message, olli -> tool, when the turn ends:

```json
{"type": "reply", "request_id": "r42", "ok": true, "text": "All lights are off."}
```

(`input` then carries the same `request_id`.) The reply crosses from the chat thread to the tool worker
thread, where olli has had races, and "the turn is finished" needs care with tool follow-ups. It gets
its own design pass after stage 1 has been used for a while.

## Answer back without an olli change: `/ask` + `reply_to_outside` (built 2026-12-23)

Instead of olli sending a `reply` message (stage 2 above), the question itself says how to answer. `POST /ask` sends:
"Message from claude-code (a program, not the user), request r1a2b3c: blink the lights. When you have done what it
asks, call the tool reply_to_outside with request_id r1a2b3c and one plain sentence saying what you did or found."
The HTTP call stays open. The door registers a second tool, `reply_to_outside(request_id, text)`; olli's model calls
it after doing the work, which is an ordinary olli -> tool `call`, so nothing in olli changes and the reply reports
what the real tool result said. The door hands the sentence to the waiting call. Limits: 60 s wait (then `504`), 4
waiting at once, reply cut to 1000 characters, an id that is not waiting is an error for the model. Costs one extra
model call per ask, and depends on the model making it. Tried live on ron 2026-12-23: the time, the lights and a Shakespeare line each came back as olli's one-sentence reply in about 1 second, and second-guess reviewed each once.

## Config, keys, safety

`~/olli_files_<name>/outside_ai.json`, found through olli's `identity` message (like the mcp_bridge:
every call gets `503` until olli names a profile). Nothing is allowed until a caller is added, with
`outside_ai --profile NAME --new-caller NAME` (makes the key file and the config entry). The port is a
command-line option (`--port`, default 47604), not a config field.

```json
{ "max_text": 300,
  "callers": { "claude-code": { "key_file": "outside_ai_key_claude-code.txt", "max_per_minute": 6 } } }
```

- One random key per caller (mode 0600, never logged), so you can tell who asked and revoke one.
- Loopback only; requests with an `Origin` header are refused (stops web pages firing at localhost).
- **No allow-list of actions.** The text goes to a model that has every tool, so what it can do is
  what olli can do, as with the web page today. The text is one line, control characters removed,
  length-capped, and labelled as from a program; that reduces but cannot remove the risk of text that
  tries to instruct the model. The key, the rate limit and the log are the limits.
- The same message from the same caller within 30 s is dropped (every message of the last 30 s is
  remembered, so two messages taking turns can't get around it). Every call, accepted or refused, adds
  a line to `outside_ai_log.txt` (time, caller, result, first 80 characters; never the key).

## Using it from Claude Code

`tools/outside_ai/olli_say` - a short shell script around `curl` that reads the key file:
`olli_say --profile ron "the build finished"` (or set `OLLI_SAY_PROFILE`). A Claude Code `Stop` hook could call it when a task ends; that is a
settings change to make together.

## Testing

A stub olli (a small script speaking the link protocol) on a scratch port: the exact event, every
refusal, the profile-following `503`, nothing sent when refused. Then the live test above.

## Open questions

1. **Away.** Olli doesn't tell tools whether you're home. A message while you're away is narrated into
   an empty room and waits in the conversation. Acceptable, or should olli hold outside messages while
   away? (The second is an olli change I haven't looked at.)
2. **How it starts.** You start it yourself, like `hue`?
3. **Callers.** `claude-code` only for now?
