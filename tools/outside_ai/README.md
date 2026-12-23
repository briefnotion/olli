# outside_ai

A door for outside programs (Claude Code first) to send olli a plain-words message. The text is checked,
labelled "Message from <caller> (a program, not the user)" and sent to olli as a message-only `event`; olli's
own model decides what to do with it. The caller is told only that it was handed over. Design and reasons:
[../../OUTSIDE_AI.md](../../OUTSIDE_AI.md).

## Build and set up

```bash
cd tools/outside_ai && make
./outside_ai --profile ron --new-caller claude-code    # makes the key file and the config entry
./outside_ai                                           # runs; the profile is learned from olli
```

`--new-caller` writes `~/olli_files_<profile>/outside_ai_key_claude-code.txt` (mode 0600, the key is never
printed) and adds the caller to `~/olli_files_<profile>/outside_ai.json`. Start the tool like the other tools
(by hand, or wherever you start them). It listens on `127.0.0.1:47604` only (`--port` changes it) and does not
need olli to be running first.

Until olli's `identity` message names a profile, and again whenever olli is disconnected, every call is answered
`503`. `--profile NAME` (or `--dir PATH`) fixes the folder from the start instead.

## Calls

All need the caller's key in an `X-Olli-Key` header.

| Call | What it does |
|---|---|
| `POST /say` | Body is `{"text": "..."}` (Content-Type JSON) or the plain text itself. Sends it to olli. Answers `{"ok":true,"queued":true}`. |
| `POST /ask` | Same body as `/say`, but the call is held open until olli answers. The message olli gets carries a request id and asks it to call the tool `reply_to_outside` with that id and one sentence when it has done the job. Answers `200 {"ok":true,"request_id":"r1a2b3c","reply":"..."}`, or `504` if olli did not reply within 60 s (`--ask-timeout`), or `503` if olli disconnected meanwhile. At most 4 asks wait at once (`429`). Asking the same question twice is allowed. |
| `GET /status` | `{"ok":true,"olli_connected":...,"profile":...}`. Sends nothing to olli. |

Refusals: `401` bad or missing key, `403` the request has an `Origin` header (a web page), `400` no text, `404`
unknown call, `413` text over `max_text` (default 300) or request too big, `429` rate limit, `503` olli or the
profile is not there. The same text from the same caller within 30 s is answered `200` with `"queued": false`
and not sent again.

`olli_say` wraps the calls: `./olli_say --profile ron "the build finished"`, `./olli_say --profile ron --status`,
`./olli_say --profile ron --ask "what lights are on?"` (prints olli's reply; `--wait N` sets how long curl waits, default 75).

How `/ask` gets its answer back without any olli change: the door registers a second tool for olli's model,
`reply_to_outside(request_id, text)`. Olli calls it like any tool, the door matches the id to the waiting HTTP call
and sends the sentence back. It only works if the model actually makes that call; if it forgets, the caller gets the
`504`. An id that is not waiting (answered, timed out, or never issued) is an error the model can read. The reply is
the model's own one-sentence report (in its persona's voice), not a clean machine value.

## Config

`~/olli_files_<profile>/outside_ai.json` (written with no callers if missing):

```json
{ "max_text": 300,
  "callers": { "claude-code": { "key_file": "outside_ai_key_claude-code.txt", "max_per_minute": 6 } } }
```

Every call, accepted or refused, adds a line to `outside_ai_log.txt` in the profile folder: time, caller, call,
result and the first 80 characters of the text. Keys are never logged. There is also a global limit of 20
messages a minute across callers.

## For olli's model

It registers one read-only tool, `get_outside_requests`: the last 10 log lines, for "who has been sending you
messages?".

## Tests

`python3 tests/test_outside_ai.py` runs the tool against a stub olli on scratch ports, with `HOME` pointed at a
temporary folder. It never touches a real profile or olli's real port.
