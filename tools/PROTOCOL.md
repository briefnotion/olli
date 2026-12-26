# Remote tool protocol

Lets a standalone program (anywhere on the network, localhost for now)
register itself as an olli tool at runtime, without olli ever having
tool-specific code for it. On olli's side this is handled by one general
`TOOL_REMOTE` class (one instance per connection) implementing the same
`TOOL_BASE` interface (`configure`/`register_tool`/`check`/`monitor_tool`,
see `source/tools.h`) as every hardcoded tool - `TOOL_REMOTE` never knows
what program it's proxying for, it just relays whatever JSON that program
registered.

**Writing a new remote tool?** Start from
[`tools/template/`](template/template_tool.cpp) - copy the directory, fill
in the spots marked `CUSTOMIZE`, and all the connection/registration/
heartbeat/reconnect plumbing described below (shared by every tool via
[`tools/olli_link/olli_link.hpp`/`olli_link.cpp`](olli_link/olli_link.hpp))
is already handled. See [`tools/template/README.md`](template/README.md)
for the exact steps, and [`tools/clock/clock.cpp`](clock/clock.cpp) for a
fuller worked example (a real ASCII-art clock) of the tool-specific logic
itself - timers and identity handling.

Status (2026-08-22): All 7 steps of the original plan are done and confirmed
working end-to-end against a real olli session - see git history for
exactly what changed at each step. Summary of what's there:

- **Steps 1-2** - `REMOTE_TOOL_LISTENER` (`source/remote_tools.h`/`.cpp`)
  accepts connections non-blocking, once per `process()` tick.
  `tools/clock/clock.cpp` proves the protocol from the far end.
- **Step 3** - `REMOTE_TOOL_LISTENER::poll()` parses a completed `register`
  handshake and hands off `{fd, tools}`; `main.cpp` wraps that in a
  `TOOL_REMOTE` and calls `ollama_system::register_remote_tool()`.
  `tools_list`'s `register_tool()` calls moved from `open()` (once, at
  startup) to `send()` (every request), so a remote tool joining mid-session
  shows up on the very next request instead of never. Not permission-gated
  (see the class comment in remote_tools.h for why).
- **Step 4** - `TOOL_REMOTE::check()` forwards `{type: call, call_id, name,
  arguments}` and blocks (5s timeout) for the matching `{type: result,
  call_id, result|error}` - `read_line_blocking()` uses `select()`, and
  keeps a persistent `read_buffer` so bytes beyond the current line aren't
  dropped. Along the way, fixed a real latent bug: writing to a closed
  socket raises `SIGPIPE`, whose default disposition kills the whole
  process - `main()` now ignores it globally (`std::signal(SIGPIPE,
  SIG_IGN)`).
- **Step 5** - `TOOL_REMOTE::monitor_tool()` polls (non-blocking) for an
  unsolicited `{type: event, message}` line and feeds it into
  `chat.integrate_tool_result()`, same as `TOOL_TIMER`'s expired-timer
  alert. Known limitation: if an `event` arrives at the exact moment
  `check()` is blocked waiting for a `result`, it gets consumed as the
  (mismatched) result and treated as a protocol error instead of reaching
  `monitor_tool()` - not live for `clock.cpp` (never pushes mid-call), but
  real for anything that might.
- **Step 6** - `TOOL_BASE` gained a fifth method, `is_alive()` - unlike the
  other four, a default (non-pure) virtual (`return true`), since every
  hardcoded tool's answer is permanently true; only `TOOL_REMOTE` overrides
  it. `ollama_system::process()` checks it every tick right after
  `monitor_tool()` and erases anything dead from `tools_list`, logged as
  `[RemoteTools] Removed N disconnected tool(s)`. A failed write or a timed-
  out call both call `mark_dead()` too, not just a cleanly closed
  connection.
- **Step 7** - `tools/clock/clock.cpp` has a real display: a big ASCII-art
  digital clock (block-character digits, "tty-clock" style) plus the date.
  `'q'`/Ctrl+C quits cleanly. The stub's canned test event (used to prove
  the push path during Steps 5-6) has since been removed - `clock.cpp`
  doesn't fire anything unprompted anymore. (The raw-ANSI redraw/
  `RawTerminal` this originally used is gone - see "Standardized display"
  below.)

Remaining open items from the steps above: the event/call interleaving gap
(Step 4/5), and the fact remote tools only register with the main chat
instance, not background task-runner/jump instances (the Scope section
below).

### Heartbeat + reconnect (in progress, 2026-08-22)

Added after the 7 original steps, to answer two related gaps: neither side
had a way to notice a *hung* (not crashed - a cleanly closed socket is
already detected) peer during an otherwise idle stretch, and `clock.cpp`
could only ever be started *after* olli was already listening, with no way
to recover if olli restarted.

- New message types: `ping`/`pong` (see Message shapes below). Both sides
  track time-since-last-received (any message counts, not just these two)
  and time-since-last-sent; idle 5s -> send a ping, nothing received for
  15s -> presume dead (`TOOL_REMOTE::mark_dead()` on olli's side).
- `clock.cpp`'s `main()` is now a persistent outer loop rather than
  "connect once or exit": not connected -> retry every 3s while still
  redrawing the display -> connected -> normal operation, heartbeats
  included -> back to "not connected, retrying" the moment a read fails or
  the dead-timeout trips. The display never blocks on any connection state.
- Worth being explicit about what this does and doesn't add: on loopback, a
  *crashed* peer (killed process) gets its socket closed by the OS almost
  immediately regardless of a heartbeat - the real value here is catching a
  *hung*, not-yet-crashed peer (which a clean-close event never would), and
  it's what makes a genuinely remote (not just localhost) deployment
  viable later, per the Scope note about "anywhere on the network, localhost
  for now."

### Identity broadcast (2026-08-24)

- New message type: `identity` (see Message shapes below), olli -> tool,
  sent once right after registration completes - `main.cpp` calls
  `TOOL_REMOTE::send_identity()` (`source/remote_tools.h`/`.cpp`)
  immediately after constructing the `TOOL_REMOTE`, using `CLASS_SYSTEM`'s
  new `USER_IDENTITY` (`source/helper_olli.h`/`system.h`) - see the
  architecture discussion this came out of for why that struct exists and
  lives there.
- Not tied to any lifecycle beyond registration itself: a reconnect
  re-registers from scratch (see the heartbeat/reconnect note above), so it
  naturally lands here again with no separate trigger needed. There's no
  "user changed mid-session" case to handle either - the active profile is
  fixed for olli's whole process lifetime (chosen once at startup, see
  `main.cpp`'s `[name]` argument), so `identity` is genuinely sent-once per
  connection, not something that can go stale while still connected.
- Deliberately sends the actual identity fields over the wire (`name`/
  `full_name`/`about`), not just enough for the tool to go read
  `~/olli_files_<name>/` itself - that directory is on *olli's* machine,
  and per the Scope note above this protocol targets "anywhere on the
  network" as the long-term goal, not just loopback. A same-machine tool
  that wants to keep real per-user settings on disk is still free to use
  `name` as a lookup key into its own directory convention (see
  `tools/clock/clock.cpp`'s `handle_identity()` for a commented-out sketch
  of exactly that) - the wire message just doesn't *require* filesystem
  co-location to be useful.
- `tools/clock/clock.cpp` is the reference implementation: `handle_identity()`
  records the fields and returns a status string for the display (same
  convention as `handle_call()`); `reset_to_default_profile()`, called from
  both places the connection drops (a clean close and a heartbeat timeout),
  clears them back out so a stale identity from whoever was just connected
  never lingers for whoever (or nothing) connects next. Clock itself has no
  real per-user settings to load or revert, so both functions carry a
  commented-out sketch of what a tool that *does* have some (a Hue-lights
  remote tool's per-user scenes, say) would do there instead - copy the
  shape, not the emptiness, when building the next one.

### Remote host support (2026-08-22)

`clock.cpp` now takes an optional `[host]` argument (default `127.0.0.1`)
and `-h`/`--help`, mirroring olli's own `[name]`/`--help` convention in
`main.cpp`. This exposed a real gap the loopback-only testing so far hadn't:
a plain blocking `connect()` to an *unreachable* remote address (wrong IP,
firewalled, host down with packets silently dropped) can hang for the
platform's full TCP timeout (commonly 20-30+ seconds) - fine on loopback,
where a refusal is near-instant, but would have frozen the whole display
once a real remote host was in play. `try_connect()` now does a non-blocking
connect with a `CONNECT_TIMEOUT_SECONDS` (2s) cap via `select()` + checking
`SO_ERROR`, same shape as every other socket wait in this codebase. Traffic
volume itself is unaffected by host - during idle silence it's still
~32 bytes every 5 seconds (the ping/pong pair) regardless of whether that's
staying on loopback or actually crossing a network; the only behavior
difference for a real remote target is that reconnect attempts now fail
within a bounded 2s instead of either near-instant (loopback) or
platform-timeout-slow (remote, previously).

### Standardized display (2026-09-13)

Every remote tool with a live terminal UI (`clock`, `presence`, `hue`,
`rag_tool`) had independently reimplemented the same raw-ANSI redraw loop -
its own `RawTerminal` (raw termios + cursor hide/show), its own cursor-
positioning math, its own ad hoc idea of what to show and where. Replaced
with one shared module, [`tools/olli_display/`](olli_display/olli_display.hpp)
- the display-side counterpart to `olli_link/` on the networking side - built
on ncurses (the same from-source static `ncursesw` build `source/
CMakeLists.txt` already uses for olli's own display, per `BUILD_AND_INSTALL.md`'s
"Building ncursesw"; see each tool's `Makefile` for the link line).

Every tool's screen now has the same three-part shape, top to bottom:

1. A **tool area** - full width, owned entirely by the tool (clock's digit
   face, presence's people list, hue's light list, rag_tool's db path/
   collection count). Fixed height for a tool whose content never changes
   shape (clock); `OLLI_DISPLAY::set_tool_area_height()` for one that does
   (presence/hue's lists grow and shrink).
2. Three fixed one-line fields, common to every tool and never scrolled
   away, each redrawn only when its value actually changes:
   **connection** (from `OLLI_LINK::status()`), **profile** (from the last
   `identity` message), **status** (the last real thing the tool did - a
   call answered, a timer set, ...).
3. An **activity area** below that - named lines a tool adds/updates/
   removes itself as discrete things happen (clock: one line per running
   timer, counting down, auto-clearing 30s after it fires; presence: one
   line per home/away transition, same 30s auto-clear; rag_tool: one
   persistent line for the last periodic sync, no auto-clear since it's
   infrequent enough to want visible until the next one). hue doesn't use
   this yet - the flash-cancel timer would be a natural fit, deferred since
   it needs new state tracking to show a real countdown, not just relaying
   an existing value.

`identity` handling on all four no longer writes a redundant "Identified:
X" to the status line - the Profile line already shows that, live, every
tick; a one-shot status message on top of it just repeated the same fact
and blotted out whatever real tool activity was there before. Found via
live testing (`presence` had a worse version of the same bug: a "Polled N
people" status re-stamped over the status line on literally every tick,
so a real "Call answered" result never stayed visible longer than 200ms).

Two more bugs found only by actually running these against a real
terminal, not just compiling:
- `hue`'s per-light color swatch used to be raw ANSI truecolor escapes
  (`\033[38;2;r;g;bm...`) baked into the row string - ncurses doesn't
  interpret escape sequences in `waddstr()`, so this printed as literal
  garbage. Replaced with real ncurses color pairs, dynamically allocated
  per unique RGB via `init_extended_color`/`init_extended_pair`. The
  column where the swatch starts was also being computed as
  `std::string::size()` (a byte count) rather than actual terminal
  columns - `brightness_bar()`'s block/shade characters are 3-byte UTF-8
  but 1 column each, so that overshot by ~20 columns. Fixed with a
  `display_width()` helper that counts non-continuation UTF-8 bytes
  instead - same "byte count isn't proportional to column count" pitfall
  `clock.cpp`'s `BigClock` struct already tracks its own width to avoid.
- `rag_tool`'s periodic auto-sync calls `sync_profile_collections()`
  (`tools/rag/rag_db/rag_sync.cpp`, shared with `rag_admin`), which prints
  a per-file progress line straight to `std::cout` - fine for `rag_admin`'s
  plain terminal, but a raw stdout write in the middle of an ncurses
  redraw cycle corrupts the display (ncurses has no idea the write
  happened, so its next redraw repositions the cursor based on a screen
  state that's now wrong - confirmed live: a sync produced pages of text
  scattered at random screen positions). `sync_profile_collections()` and
  `sync_collection()` both gained a `verbose` parameter (default `true` -
  `rag_admin`'s call site is unchanged); `rag_tool` passes `false`.

A note on ports: `tools/outside_ai/` also opens a small HTTP listener of its own (port **47604**,
loopback only) for outside programs to call. That is not part of this protocol - the tool is still
an ordinary client of olli's port 47601; the HTTP side only feeds it messages to forward as `event`s
and takes olli's answer from an ordinary `call` (the tool `reply_to_outside`).

## Two servers: olli and subcon

A tool can be reachable by two servers at once: olli's own listener
(port **47601**, above) and the subcon tool's (`tools/subcon/`, port
**47603**). Subcon acts as a mini-olli and speaks this protocol identically -
`register`/`identity`/`call`/`result`/`event`/`ping`/`pong`, same shapes,
same newline-delimited JSON. Roles do not swap: tools stay clients, dialing
out to both. In code a tool holds **two `OLLI_LINK`s** (`tools/olli_link/
olli_link.hpp`), one per server; the second is built from the same register
message with `SUBCON_TOOL_PORT` as its fourth constructor argument. The class
itself stays one-link-per-server (own socket, queue, heartbeat, single-
instance lock - keyed by tool name plus port for non-olli ports).

Rules every tool follows when it holds both links:

1. **Same `register` message on both links** (same tool names).
2. **One loop, both fds**: `select()` watches both sockets, both links get
   `service()` every tick, calls from either are handled one at a time on the
   one thread (no new threads).
3. **Answer on the link a call arrived on** - `send_result`/`send_error` go
   out on that link only; nothing may assume a single global link.
4. **Identity arrives per link** (each server sends its own) and is handled
   as before. Per-identity state is reset only when **both** links are down
   (`all_links_dropped()` in `olli_link.hpp`), so one server disconnecting
   never wipes state the other link still relies on.
5. **Events that trace back to a call** (a clock timer expiring, `origin_id`)
   go out only on the link that made that call. **Ambient events** (nothing
   asked for them - presence arrival/departure and its `user.presence` var)
   go out on **both** links. On (re)connect of a link, a tool with ambient
   state resends its current state as an event on **that link only**
   (presence sends a message-less `user.presence` var event, which olli
   applies without narrating) so a late-connecting or restarted server learns
   it immediately.
6. **A subcon that isn't running is never an error**: its link quietly keeps
   retrying every few seconds, never touches the olli link, the tool's
   behavior, or the status line beyond a short `subcon: connected / not
   connected` indicator (`subcon_link_indicator()`).

A tool can also ask subcon's model to answer a question about some text (an
`event` with `var` `ai.judge`); see [`SERVICES.md`](SERVICES.md).

## Scope (for this first pass)

A remote tool registers with olli's **main chat instance only** - not
background task-runner instances, not jump-phrase instances. Each of those
builds its own `tools_list` via its own `open()` call; teaching them about a
live socket registry is a bigger coordination question this first pass
doesn't need to answer. Revisit if a real need for it shows up.

## Transport

- Plain TCP. Olli listens on port **47601** ("olli's remote-tool port" -
  distinct from Ollama's own 11434, which olli is a *client* to, not a
  server on).
- The listening socket's only job is `accept()`ing new connections, checked
  non-blocking once per `ollama_system::process()` tick - same tick-based
  poll shape already used for Voca transcripts, TTS state, and the
  response/thinking/log output buffers, not a blocking `accept()` call that
  could stall the whole program.
- The moment a connection is accepted, it becomes a separate, persistent,
  two-way socket dedicated to that one program - the listening socket goes
  straight back to waiting for the next connection, unaffected. A second
  remote tool connecting later gets its own independent channel; neither
  program's traffic touches the other's.
- One JSON object per line (newline-delimited JSON) in both directions.
  Chosen over length-prefixed framing for simplicity - easy to read/write by
  hand (`nc localhost 47601`), no binary header to get right.

## Message shapes

Six message types, distinguished by `"type"`.

### `register` (tool -> olli, sent once, right after connecting)

```json
{"type": "register", "tools": [
    {
        "name": "get_clock_time",
        "description": "Returns the current time from a networked clock.",
        "parameters": {
            "type": "object",
            "properties": {
                "format": {"type": "string", "description": "strftime format string"}
            },
            "required": ["format"]
        }
    }
]}
```

- `tools` is an array, not a single object, so one program can register more
  than one callable name (mirrors `TOOL_GET_CURRENT_TIME` registering both
  `get_current_time` and `get_current_date` from one class).
- Each entry needs both `description` (prose, for the model to know *when*
  to reach for it) and `parameters` (a JSON-schema, for the model to know
  *how* to call it - what arguments to construct). Prose alone isn't enough;
  this is the same shape every hardcoded tool's `register_tool()` already
  builds via `add_tool()` (see `source/tools.cpp`), just supplied externally
  instead of written in C++.
- A tool whose list can change while it runs (`tools/mcp_bridge/`) announces the new list the only way olli understands: it drops the
  connection and registers again (`OLLI_LINK::set_register_message()` does exactly that). There is no "update tools" message.
- On olli's side, `TOOL_REMOTE::register_tool()` does nothing but re-emit
  this array into the `tools` JSON sent to Ollama - no tool-specific code.

### `identity` (olli -> tool, sent once, right after registration completes)

```json
{"type": "identity", "name": "ron", "full_name": "", "about": ""}
```

- Who's running olli right now - `name` mirrors the profile name that
  selected `~/olli_files_<name>/` (empty for the shared/no-profile default),
  `full_name`/`about` are whatever's set on `CLASS_SYSTEM`'s `USER_IDENTITY`
  (`source/helper_olli.h`), also empty if unset. All three are always
  present in the message, even when empty - a tool can rely on the keys
  existing rather than needing `.value()`-style fallbacks for missing ones.
- One-way, not a `call` - there's no matching `result` to send back.
- See the "Identity broadcast" status note above for the full design
  reasoning (why it's sent fields-and-all instead of just enough to look up
  a local file, why there's no "identity changed" case to handle, etc.) and
  `tools/clock/clock.cpp`'s `handle_identity()`/`reset_to_default_profile()`
  for the reference implementation.

### `call` (olli -> tool, when the model invokes one of its registered names)

```json
{"type": "call", "call_id": "abc123", "name": "get_clock_time", "arguments": {"format": "%H:%M:%S"}}
```

- `call_id` echoes the tool_call id Ollama assigned (`ToolCall::id`,
  `source/ai_systems.h`), so the eventual `result` can be matched back to the
  right pending call.

### `result` (tool -> olli, in response to a `call`)

```json
{"type": "result", "call_id": "abc123", "result": "14:32:07"}
```

or, on failure:

```json
{"type": "result", "call_id": "abc123", "error": "clock hardware not responding"}
```

- `result` is a plain string, matching how every hardcoded tool already
  works - `handle_tool()` hands `send_tool_result()` a plain formatted
  string, never JSON (see the "JSON in, plain string out of the tool"
  discussion this spec came out of). `TOOL_REMOTE` doesn't change that
  convention, it just receives the string over a socket instead of computing
  it in-process.
- Optional `special_instruction` (2026-09-10) - replaces the generic
  "be concise, no jargon" framing `ai_root::integrate_tool_result()`
  (`source/ai_root.cpp`) uses when narrating a result back to the user, with a
  custom instruction for this one result instead - e.g.
  `tools/rag/rag_tool/rag_tool.cpp`'s `rag_get_document` sets one asking
  the model to relay a full document's content verbatim rather than
  summarize it. Omit for the default framing, same as every remote tool
  got before this field existed. A nudge to the model, not a guarantee of
  exactness - see that tool's own comment for why a genuine guarantee
  needs a different mechanism entirely (a side channel bypassing narration,
  not yet built).

  ```json
  {"type": "result", "call_id": "abc123", "result": "...", "special_instruction": "Relay this in full, verbatim - do not summarize."}
  ```

- Optional `attachment` (2026-09-10) - this is the genuine guarantee
  `special_instruction` above can't provide: exact data that reaches
  olli's `COMMS::TOOL_ATTACHMENTS` (`source/comms.h`) directly, bypassing
  the model's own narration/generation entirely, unlike `result` and
  `special_instruction`. An object with `type`/`label`/`content` -
  `type` is a plain string, not a fixed enum, so a new kind never needs
  a wire-format change to exist, only wherever actually *reads* type
  needs to learn the new value (same spirit as a remote tool's own name
  never needing olli-side code to exist). `"document"` (label = a
  title, content = the full text) is the one real producer so far
  (`rag_get_document`). Omit for a result with nothing to attach, same
  as every remote tool got before this field existed. As of this field's
  introduction, olli's display side (`source/user_io.cpp`) only actually
  renders the `"link"` type (from `TOOL_WEB_SEARCH`, not a remote tool at
  all) - a `"document"` attachment reaches `COMMS::TOOL_ATTACHMENTS`
  correctly but doesn't yet render as anything sensible; that's separate,
  not-yet-built display work (see `TODO.md`'s Display / OUTPUT_CLASS
  section), not a reason to hold off setting this field now.

  ```json
  {"type": "result", "call_id": "abc123", "result": "...", "attachment": {"type": "document", "label": "Notes / gardening.txt", "content": "Tomato plants need..."}}
  ```

### `event` (tool -> olli, unsolicited - not a response to any `call`)

```json
{"type": "event", "message": "Alarm: wake up!", "origin_id": "abc123"}
```

- `TOOL_REMOTE::monitor_tool()` polls its socket each tick; if an `event`
  line is waiting, `message` gets forwarded into `chat.integrate_tool_result()`
  unprompted, asking the model to narrate/acknowledge it in persona - e.g.
  `tools/clock/clock.cpp`'s `set_timer` noticing an expired timer.

- `origin_id` (2026-09-22) - a "birth certificate" for this event: which
  `call`'s own `call_id` set up whatever just produced it, if anything did.
  `tool_worker`'s queues (`source/tool_worker.h`) are shared by every
  `ollama_system` instance in the program (the main chat, a task-runner
  script's own instance, a delegate's own instance), and an event has no
  natural way to say who it's *for* - unlike a `result`, nothing asked for
  it. Reusing the id of whatever call originally created the standing
  state behind it (e.g. the `set_timer` call a timer's later expiry traces
  back to - see `tools/clock/clock.cpp`'s `ActiveTimer::origin_call_id`)
  lets whichever instance drains this event (`source/ai_root.cpp`'s
  `process()`, PART 5) recognize "this is mine" from "this is a leftover
  from somewhere else" and narrate it honestly either way, instead of
  always implying it just answered whatever the current conversation
  happens to be about. Required, not optional - a tool with no
  originating call at all (a purely ambient one, e.g. `presence`'s
  arrival/departure) sends the reserved `EVENT_NO_ORIGIN_ID` value instead
  of omitting the field, so there's always exactly one lookup to do, never
  a missing-field special case: `"no_origin_call"`
  (`tools/olli_link/olli_link.hpp`'s `EVENT_NO_ORIGIN_ID`, mirrored by
  `source/remote_tools.h`'s own copy of the same constant - see the
  "Repo / build layout" section for why these are two independent copies,
  not one shared definition). `OLLI_LINK::send_event()` defaults to it
  automatically, so a tool with nothing to say here needs no code change
  at all. This does not yet *redirect* an event to its rightful owner if
  that's a different, still-live instance than whichever happened to drain
  it first - only lets the draining instance narrate honestly about
  whether it's actually its own. Real redirection is a bigger, still-open
  question (see `TODO.md`'s tool_worker event/result correlation entry).

- Optional `action` field - a real tool call for olli to execute itself,
  separate from (and in addition to) `message`'s narration:

  ```json
  {"type": "event", "message": "...", "action": {"tool": "set_hue_light", "arguments": {"light_id": "all", "on": false}}}
  ```

  `action.tool`/`action.arguments` are handed to the exact same dispatch
  `ollama_system::handle_instance_tools()` uses for a call the model issued
  itself (matched against `tools_list` by name) - so this works for *any*
  registered tool, built-in or remote, with no tool-specific code anywhere
  in this path. Queued via `pending_tool_calls` (`source/ai_root.h`) rather
  than injected into the model's own `last_received.tool_calls`, since the
  latter gets reset at the top of every `send()` call and could silently
  drop a queued action if a new turn started first.

  This exists because `message`/narration alone was never reliable for
  "when the timer goes off, actually do X" - it depended on the model
  correctly inferring and re-issuing a real action from a text hint at the
  right moment, with less context than it had when the timer was first set.
  `set_timer`'s `on_expire_tool`/`on_expire_arguments` params (see
  `tools/clock/clock.cpp`) are what let the model pre-author this action
  once, up front, instead. Still subject to the same
  `PROPS.max_tool_calls_per_turn` cap every tool call is (see ai_root.h) - one
  action barely dents that budget, and one uniform rule for every
  execution, regardless of origin, is simpler to reason about than a
  separate exemption.

- Optional `var` field (2026-09-26) - a generic olli-side state update this
  event represents, separate from (and independent of) `action` above:

  ```json
  {"type": "event", "message": "Ron just got home.", "var": {"name": "user.presence", "value": "near"}}
  ```

  A plain `{name, value}` pair, both plain strings - `name` isn't an enum
  or a fixed list on the wire (same "no header-wide change for a new kind"
  reasoning `attachment`'s own `type` field above uses); it's just up to
  whichever olli-side code reads a given name (`source/ai_root.cpp`'s own
  event-draining loop, PART 5) whether it does anything with it. Deliberately
  its own field rather than reusing `action`'s slot - a presence transition
  already legitimately uses `action` for that person's own configured
  `on_near_action`/`on_away_action`, and a single JSON object can't carry
  both a real tool-call payload and a state-update payload at once.

  Right now the one real producer is `tools/presence/presence.cpp`, sending
  `{"name": "user.presence", "value": "near"}` or `"away"` on every
  transition, read by `source/ai_root.cpp` into `COMMS::user.presence`
  (`source/comms.h`/`source/helper_olli.h`'s `USER_IDENTITY`). Assumes
  exactly one tracked person per olli profile - a profile with more than
  one configured person in `presence_settings.json` would have whichever
  transitions last clobber this for both, since nothing here knows which
  configured person is actually "the" olli user for that instance. Not
  handled - not a real config as of this writing.

### `ping` / `pong` (either direction - heartbeat, see the status note above)

```json
{"type": "ping"}
```
```json
{"type": "pong"}
```

- Sent by whichever side has gone 5s without sending anything else. The
  other side replies with `pong` immediately on receiving a `ping` - either
  message counts as proof of life either way, so a side that's actively
  sending calls/results/events never needs to also send pings; this only
  fires during an otherwise-idle stretch.
- No fields beyond `type` - there's nothing else either side needs to say.

## Repo / build layout

- `tools/<name>/` per remote tool (e.g. `tools/clock/`), each with its own
  build (own `CMakeLists.txt` or plain Makefile) - never folded into the
  main `olli` CMake target. Keeps each tool's build/versioning independent
  of olli's own (much heavier) build, even though the source lives in the
  same repo for now. Splitting a subdirectory out into its own repo later,
  if one ever needs a genuinely separate release cadence, is a clean move
  from here - not a decision this locks in.
- Shared `tools/olli_link/` library (2026-09-01) - the connect/reconnect/
  heartbeat/framing plumbing (`OLLI_LINK`, originally split out within
  `tools/template/` on 2026-08-25) now lives once, at `tools/`-level, not
  copied per tool. Every tool's `Makefile` points at it via
  `-I../olli_link` and builds `../olli_link/olli_link.cpp` alongside its
  own `.cpp` - see `tools/template/README.md`'s "Layout" section for the
  boundary between this shared file and each tool's own tailored logic
  (what it registers, how it answers a call). `tools/clock/` and
  `tools/presence/` used to hand-roll the identical plumbing inline before
  this - keeping that many copies in sync by hand is exactly what forced
  the consolidation; `tools/clock/clock.cpp` is still the fullest worked
  example of the *tool-specific* logic (timers, identity handling), just no
  longer of the connection plumbing itself. Each tool's build otherwise
  stays fully self-contained - own `Makefile`, own binary - only this one
  piece is shared.
