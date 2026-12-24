# TODO

Guiding principle for all of the below: keep code simple, easy to read, and
well compartmentalized. That's the bar for new work here, not just a nice-to-have.
Before writing a new function, check `helper_olli.cpp`/`.h` and
`tools_helper.cpp`/`.h` for an existing one to reuse. When adding a new
function that's frequently used and well-tested, put it in one of those two
files rather than leaving it local to a single caller: `helper_olli` for
general-purpose helpers, `tools_helper` for helpers reused across tools but
not needed elsewhere.

## New tools

- **Text file tool** - let olli create, modify, and delete simple text files
  (e.g. notes), presumably scoped to a dedicated directory under
  `~/olli_files/` rather than anywhere on disk.
- **Tool-help tool** - a way to ask olli what tools it has and what they do,
  loading/displaying that info at runtime. Could be built on top of the text
  file tool above (help text stored as plain files) rather than hardcoded.
- **RAG support - first working version done (2026-09-08).** Three programs
  under [`tools/rag/`](tools/rag) (see [`tools/rag/README.md`](tools/rag/README.md)
  for the full design): `rag_db`, a shared SQLite storage/embedding/chunking
  library; `rag_admin`, a standalone menu-driven maintenance program;
  `rag_tool`, a remote tool ([`tools/PROTOCOL.md`](tools/PROTOCOL.md))
  registering `rag_list_collections`/`rag_search` with a live olli.
  Embeddings via Ollama's already-pulled `nomic-embed-text`. Verified
  end-to-end against a real running olli session, not just compiled - that
  live testing caught and fixed two retrieval-quality problems worth
  knowing about before touching this code: `nomic-embed-text` needs its
  `search_document:`/`search_query:` prefix convention (dropping it
  measurably hurt ranking), and the original 400-word chunk size was
  diluting embeddings on jargon-dense documents by merging multiple
  subsections into one chunk (dropped to 150 words). Not yet built: a
  chat_log-aware importer (the "conversations" collection is
  manual-export-then-import for now) and olli auto-importing its own
  conversations.
  - **Done 2026-09-09: profile-aware database + folder-based sync.**
    `rag_tool` now follows olli's `identity` message the way
    `clock.cpp`/`presence` follow it for their own per-profile state -
    starts on the shared `~/olli_files/rag.db`, switches to
    `~/olli_files_<name>/rag.db` on `identity`, switches back on
    disconnect; an explicit CLI argument still overrides this permanently
    for testing. `rag_admin` takes a bare profile name the same way. Bigger
    change: `rag_admin` no longer imports an arbitrary file path - each
    collection now owns a folder (`~/olli_files_<profile>/collection/<name>/`,
    `profile_collection_dir()` in `rag_db.hpp`), and "Update database" does
    a real three-way sync against it (new file -> import, unchanged content
    -> skip via a stored `content_hash`, changed content -> delete and
    reimport, source file gone -> delete the document) - safe to run
    repeatedly. Verified all four cases live.
  - **Done 2026-09-09: fixed a real truncation bug, added
    rag_search_documents/rag_get_document.** Live testing with real notes
    (calipers/M2-screws-style "I know it's in there somewhere" scenario)
    found `rag_tool`'s `handle_search()` was truncating every chunk to 300
    characters before handing it to the model - a 150-word chunk runs
    600-900+ characters, so the model was routinely told "not found" for
    content that had, in fact, been retrieved correctly, just cut off
    before the relevant part. Fixed by sending full chunk text (chunks are
    already bounded by `chunk_text()`, so no new cap needed). Also added
    two tools once that scenario was thought through fully:
    `rag_search_documents` (same ranking as `rag_search`, deduplicated to
    one result per *document* instead of per chunk - "what do I have on
    this topic" survey, not "find the passage") and `rag_get_document`
    (fetch one document's complete original content by title+collection,
    once identified from either search). Needed a new `documents.content`
    column storing the full original text verbatim - reconstructing it
    from overlapping chunks would have been lossy/duplicated at chunk
    boundaries. Deliberately did *not* build search pagination/exclusion
    ("show me the next 5") - `rag_search_documents` covers the same need
    by surveying everything relevant in one call instead. Verified all of
    this against a scripted fake-olli (not just a live model, which can't
    be trusted to pick exact test arguments) - registration, both search
    tools' ranking/dedup, full-document fetch, and both error paths all
    confirmed.
  - **Done 2026-09-09: case/extension-tolerant name matching.** A real
    live test showed `rag_list_collections` telling the model a collection
    was named "Notes," then every follow-up call using "notes" instead and
    failing a plain case-sensitive match, every time, even though the
    collection was right there. `collections.name` and `documents.title`
    are now `COLLATE NOCASE`; `find_document_by_title()` also falls back
    to comparing both sides with any file extension stripped, since a
    model asked for a document by name tends to drop the extension it was
    shown too ("misc_notes" for a document titled "misc_notes.txt").
    Deliberately didn't rename stored titles to drop extensions outright -
    that would risk two same-name-different-extension files colliding.
    Verified against a real scripted rag_tool connection (not a live
    model - needed a test harness robust to a stray already-running
    `clock` tool racing for the same port, which is what falsely looked
    like a failure on the first two attempts).
  - **Done 2026-09-09: rag_admin menu caught up with everything above.**
    Removed "Delete a document" - now actively counterproductive under the
    folder-sync model (deleting just the DB row while its source file is
    still on disk just gets it reimported on the next "Update database").
    Added "Delete collection" (DB-only via the same cascading delete a
    document already used, folder/files deliberately left untouched -
    verified live: deleted, confirmed files survived, recreated + resynced,
    got all 6 documents back exactly), "Edit collection description", and
    two menu options mirroring rag_tool's newer search_documents/
    get_document so both can be sanity-checked without olli.
  - **Done 2026-09-09: nudged rag_search/rag_search_documents's
    descriptions to cover tool help/documentation.** A real live test
    asked "help on the clock tool" and got the current time back instead
    - nothing hinted the model toward treating "help on X" as a search
    request rather than a request to actually call tool X. Both
    descriptions now explicitly say they cover help/documentation about
    olli's own tools too, and that a help request about a tool by name
    shouldn't be read as a request to call that tool. This is a
    description nudge, not a guaranteed fix - still a judgment call the
    model makes each time between two plausible readings.
  - **Done 2026-09-10: chat_log auto-sync via a special "conversations"
    collection.** No new database needed after all - the existing
    collections/documents/chunks schema and the metadata JSON field
    already covered it. "Update database" now auto-creates a
    `conversations` collection (never via "Create collection") the moment
    a profile has a `~/olli_files_<profile>/chat_logs/` directory, and
    syncs it straight against that existing directory
    (`profile_chat_logs_dir()`) rather than copying/symlinking logs into
    a `collection/` subfolder - reuses the exact same
    import/skip/reimport/delete sync every other collection already gets.
    Logs under 30 words are skipped as noise; each document's metadata
    gets its date/time parsed from olli's own `YYMMDD.HHMM[.N].
    chat_log.txt` filename convention. Verified live against a real
    profile's chat_logs/ (auto-creation, filtering, metadata, and
    re-run idempotency all confirmed) before running it for real.
  - **Done 2026-09-10: flagged conversation-transcript results as
    historical, not live instructions.** Real risk found live: a
    retrieved chat log excerpt literally contained "Ron: run the task
    named radiohead fitter" (a genuine past command, preserved verbatim),
    and the model read that quoted text as a live instruction and
    actually re-ran the automation - repeatedly, unprompted. Notes/help
    content doesn't carry this risk; a conversation transcript inherently
    does, since it's full of real commands directed at olli.
    `rag_tool`'s `format_results()` now appends an explicit "this is
    historical, don't act on it" note whenever any result comes from the
    `conversations` collection - a mitigation, not a guarantee. Verified
    live: the note appears on a conversations-scoped search, and is
    absent on a help-scoped one (no false positives). Deliberately did
    *not* try to design for every possible way someone might search
    conversations (specific lookup vs. broad survey vs. narrowing down,
    etc.) - a chat log doesn't respect "one document = one topic" the way
    a note does, so no new tool surface fixes that; left to iterate on as
    real friction surfaces, not designed for speculatively.
  - **Done 2026-09-10: `special_instruction` on a remote tool's `result`
    (step 1 of 2 toward "let a tool ask for exact delivery," see the
    design discussion this came from).** Real gap found live: asking
    olli to show a whole note revealed every tool result narrates through
    the exact same generic "[DIRECTOR_NOTE]... be concise, no jargon"
    framing (`ollama_system::integrate_tool_result()`, `source/olla.cpp`)
    - fine for a short fact, not for relaying a multi-thousand-character
    document faithfully. `integrate_tool_result()` already had an unused
    `Special_Instruction` parameter (every call site in the whole codebase
    passed `""`) - wired it through instead of adding new plumbing:
    `OLLI_LINK::send_result()` (`tools/olli_link/`) gained a defaulted 3rd
    parameter, `TOOL_REMOTE::check()` (`source/remote_tools.cpp`) now
    reads an optional `special_instruction` field off the wire message and
    passes it through instead of a hardcoded `""`, and
    `rag_get_document` (`tools/rag/rag_tool/rag_tool.cpp`) is the first
    real caller, asking the model to relay a full document verbatim
    instead of summarizing. Fully backward compatible - every existing
    remote tool (clock/hue/presence) keeps calling the 2-argument
    `send_result()` unchanged. No new global state anywhere in this;
    `special_instruction` flows purely through parameters already in
    every touched function's signature. Verified the wire format live
    (a scripted connection confirmed the field lands correctly); the
    receiving side (does olli's `integrate_tool_result()` actually
    narrate differently) needs a live chat turn to confirm, not just a
    scripted one.
    - **Still to do (step 2, not built)**: a genuine exact-data side
      channel - `special_instruction` only steers narration, it can't
      guarantee a huge result survives unmodified, and it can't help at
      all for a non-text result (e.g. a future screen-grab tool). The
      plan is to generalize `COMMS::WEB_LINKS`'s existing bypass-
      narration pattern (`source/comms.h`/`user_io.cpp`) to any remote
      tool, not just web search - a bigger, cross-cutting change
      (`source/remote_tools.cpp`, `tools/PROTOCOL.md`, wherever
      `WEB_LINKS` gets displayed), to be designed properly in its own
      pass rather than folded into this one.
  - **Done 2026-09-10: title matching also treats `_`/`-` as a space.**
    Found live, right after the case/extension fix above shipped: a model
    asked for "misc notes" (space) when the real title was
    "misc_notes.txt" (underscore), and failed the existing fallback since
    it only handled case and extension. `find_document_by_title()`'s
    fallback now normalizes `_`/`-` to a space too, alongside the
    existing case-fold and extension-strip. Verified live (the exact
    failing case now resolves correctly).
  - **Step 2, part 1 done 2026-09-10: `COMMS::WEB_LINKS` generalized into
    `COMMS::TOOL_ATTACHMENTS`.** The plumbing half of the exact-data side
    channel from the note above - see the dated addendum on the original
    `COMMS::WEB_LINKS` + Ctrl+L popup entry (Display / OUTPUT_CLASS
    section) for exactly what changed. Deliberately scoped
    to "upstream" only, agreed explicitly before starting: `comms.h`
    (the new `TOOL_ATTACHMENT{type, label, content}` struct),
    `tools.cpp` (`TOOL_WEB_SEARCH` now pushes `type="link"`),
    `io_worker.cpp` (`exchange()`'s drain), plus the handful of
    mechanical (behavior-unchanged) renames in `user_io.h`/`.cpp` that
    were unavoidable once the field's type changed at the source. Not
    done yet, deliberately deferred as their own separate steps: (a)
    `remote_tools.cpp`/`tools/PROTOCOL.md` wiring so a remote tool like
    `rag_tool` can actually populate `TOOL_ATTACHMENTS` at all (nothing
    but `TOOL_WEB_SEARCH` can reach it yet), and (b) the actual downstream
    display work - type-branching so a "document" entry doesn't render as
    a broken link, plus a real text viewer for it. Both need designing,
    not just coding, before either lands.
  - **Step 2, part 2 done 2026-09-10: `remote_tools.cpp`/`tools/PROTOCOL.md`
    wiring, so a remote tool can actually reach `TOOL_ATTACHMENTS`.** New
    optional `attachment` object on the wire `result` message (`type`/
    `label`/`content`, same shape as `TOOL_ATTACHMENT`) - `TOOL_REMOTE::
    check()` parses it and pushes straight into `comms.TOOL_ATTACHMENTS`
    (same `output_buffer_mutex` lock `TOOL_WEB_SEARCH`'s own writes
    already use). `tools/olli_link/`'s `send_result()` gained a matching
    4th defaulted parameter (`OLLI_ATTACHMENT` - its own type, not shared
    with `comms.h`, since `tools/` deliberately doesn't share headers
    with `source/`); every existing 2/3-arg call site is unaffected.
    `rag_get_document` (`tools/rag/rag_tool/rag_tool.cpp`) is the first
    real producer - sets `type="document"` with the full document text.
    Verified live end-to-end: connected a real `rag_tool` to a disposable
    test `olli` instance, drove an actual chat turn (via `tmux send-keys`,
    no user needed), and confirmed a `rag_get_document` call completes
    normally with no crash through the new parsing code - can't yet
    confirm the attachment is *displayed* correctly, since that's still
    the deferred step, but the plumbing itself doesn't break anything.
    Along the way, found (but didn't fix, unrelated to this change): a
    ~19-second gap between two tool calls in the same turn (real model
    thinking time) exceeded the 15-second heartbeat timeout while olli's
    own thread was busy generating, and the remote tool got marked dead
    before the second call could even be attempted - a pre-existing
    heartbeat/reconnect characteristic that'd affect any remote tool
    under a long enough gap between calls, not something introduced here.
  - **Step 3 done 2026-09-10: the actual display - numbered selection in
    the Ctrl+L popup, and a new `DOCUMENT_VIEWER` class for non-link
    attachments.** The last piece of the exact-data side channel from
    Step 1/2 above. `OUTPUT_CLASS::show_web_links_panel()`
    (`source/user_io.cpp`) now lets you type a number then Enter (or a
    blank Enter, or `q` + Enter, to just dismiss) to pick one listed
    attachment: a `"link"` entry prints its raw URL (the numbered list
    itself only ever shows the clickable label - `make_clickable_link()`'s
    OSC 8 escape hides the URL inside the escape sequence, never visible
    as plain text otherwise); anything else opens the new
    `DOCUMENT_VIEWER` (`source/document_viewer.h`/`.cpp`) on it - a
    scrollable, line-numbered, word-wrapped full-screen text viewer
    adapted from delmanel's own standalone `file_watch` program
    (`../../file_watcher`), stripped of its live-file-reload machinery
    since the content here is a fixed string already in memory, not a
    watched file on disk. Navigation: Up/Down/PageUp/PageDown/Home/End, a
    typed number + Enter to jump to that line, a blank Enter or `q` +
    Enter to quit.
    - **Two real bugs found live, both confined to `document_viewer.cpp`
      once understood:**
      1. The first version copied `file_watch`'s own `initscr()`/
         `endwin()` lifecycle, since that's how `file_watch` (a genuinely
         standalone program) legitimately owns its own screen. olli
         already has exactly one curses screen alive for its whole
         process; a *second* `initscr()` call while the first is still
         alive silently corrupts the shared `SP`/`stdscr`/`curscr`
         globals - confirmed live: it left a stray row on screen that not
         even a full window-resize rebuild (recreating every window from
         scratch) could repair. Fixed by never calling `initscr()`/
         `endwin()` here at all - the caller
         (`show_web_links_panel()`) already suspends/resumes the one real
         screen via `def_prog_mode()`/`endwin()`/`reset_prog_mode()`, and
         `DOCUMENT_VIEWER` just draws into it.
      2. Removing that alone didn't fully fix it: the viewer's own
         `cbreak()`/`noecho()`/`keypad()`/`timeout()` calls (made to
         configure curses' `getch()`) left `KEYBOARD_INPUT`'s own separate
         raw, non-blocking terminal reader broken afterward - confirmed
         live: the chat input box stopped echoing/submitting typed
         characters entirely once the viewer had been opened and closed
         once, even though its own navigation worked perfectly the whole
         time it was open. Fixed by never touching terminal modes here
         either - the viewer now reads stdin the exact same raw way
         `KEYBOARD_INPUT` already does (manual byte-level parsing of
         arrow/Home/End/PageUp/PageDown escape sequences, plus its own
         saved-and-restored `SIGWINCH` handler for resize, since
         `KEY_RESIZE` only ever arrives through curses' own `getch()`,
         which this file no longer calls), and only ever uses curses for
         drawing.
    - **A third, smaller issue found live, fixed separately.** Right
      after returning from either the viewer or a plain link view, one
      screen row (the chat/input separator, or the tools-panel border)
      could be left showing stale content indefinitely - traced to
      `ncurses_draw_focus_indicators()` (`user_io.cpp`) drawing those
      separators directly onto `stdscr` rather than into any of the four
      real windows (`win_system`/`win_chat`/`win_input`/`win_tools`),
      which are the only things `show_web_links_panel()`'s existing
      `clearok(curscr, TRUE)` actually guaranteed would get freshly
      recomposited (they already do, every tick, regardless). Fixed by
      calling `ncurses_draw_focus_indicators()` again right there on
      return, instead of leaving it to happen on its own later (which it
      always eventually did - e.g. the next real chat message resizing
      the input box - just not "now").
    - `DOCUMENT_VIEWER::show()` also takes the `WINDOW*` to draw into as
      an explicit parameter (always `stdscr` in practice) rather than
      reaching for the global implicitly, per this project's own
      no-hidden-globals convention for this refactor - raised as a direct
      question ("couldn't you just inherit the ncurses stream via the
      function call?") after the class was already working, and applied
      as a pure mechanical follow-up with no behavior change.
    - Verified live throughout on a disposable test `olli` + `rag_tool`
      instance (never the real session) - both bugs reproduced and
      confirmed fixed, full navigation, both attachment types, and a
      repeat pass scrolled to the very last line before quitting to
      confirm the stray-row fix holds under the same conditions that
      first exposed it.
  - **Done 2026-09-12: `rag_tool` now syncs on its own, every 10 minutes,
    instead of needing `rag_admin` run by hand.** The three-way sync
    (`sync_collection()`, `do_update_database()`, the special
    `conversations` handling, `chat_log_metadata()`, `MIN_CHAT_LOG_WORDS`)
    moved out of `rag_admin.cpp` into a new shared
    `tools/rag/rag_db/rag_sync.hpp`/`.cpp` - the same location (and
    Makefile-list-of-`.cpp`-files convention) `rag_db`/`rag_embed`/
    `rag_chunk` already share between both programs, so both `rag_admin`
    and `rag_tool`'s Makefiles just gained one more line each rather than
    needing a new build target. Public surface is one function,
    `sync_profile_collections(db, embedder, profile_name)`, returning a
    `RAG_SYNC_STATS` (imported/updated/unchanged/removed counts, plus a
    `skipped_busy` flag - see below) instead of printing anything itself,
    so each caller decides how to show it: `rag_admin`'s "Update database"
    is now a thin wrapper that prints the exact same "Done: X imported..."
    line it always did (verified byte-for-byte identical output);
    `rag_tool` folds a short summary into its existing one-line status
    display instead (due for a real redesign of its own, separately - not
    attempted here).
    - **Concurrency**: two separate processes can't share a `std::mutex`,
      so `sync_profile_collections()` takes a non-blocking `flock()` on a
      new `.rag_sync.lock` file next to `rag.db` (`profile_sync_lock_path()`,
      a new sibling to `rag_db.hpp`'s existing `profile_db_path()`/
      `profile_collection_dir()`/`profile_chat_logs_dir()`) for the whole
      call - whichever program loses just skips that round (`skipped_busy`)
      rather than waiting, since `rag_tool` in particular needs to stay
      responsive to the wire protocol regardless. Verified live: held the
      lock externally, confirmed `rag_admin` correctly reported "Sync
      already in progress" and left the database untouched; released it,
      confirmed a normal sync then worked.
    - **A real bug found live, not just in review**: the very first
      automatic sync could fire against the *wrong* profile.
      `OLLI_LINK::is_connected()` goes true the instant the TCP socket
      connects, but olli's own `identity` message (how `rag_tool` learns
      which profile it's actually talking to) arrives as a separate, later
      application message - the first eligible tick could (and, live,
      did) fire before that arrived, syncing the shared default
      `~/olli_files/` instead of the real profile's folder. No data
      damage in the live case (the one file present in the wrong
      profile's `chat_logs/` was too short to import), but a real risk in
      general. Fixed with a new `identity_received` flag, separate from
      `is_connected()` - the periodic sync now also waits for that (or
      `explicit_profile`, which already knows its profile for good from
      the command line and never needs to wait). Reset to false on
      disconnect, since a reconnect might be a different olli/profile.
      Re-tested clean afterward - correct profile every time.
    - `rag_tool` also now tracks the actual profile *name* alongside its
      existing `db_path` tracking (`switch_database()`'s signature grew a
      `std::string& profile_name` it keeps in sync with `db_path` at the
      same two call sites, `identity`/disconnect) - folder-based sync
      needs the name itself, not just the resulting database path.
    - Fires on the first eligible tick (immediately once connected and
      the profile's known, not after waiting a full 10 minutes), per
      design discussion; only while actually connected, since a
      disconnected `rag_tool` syncing in the background wasn't asked for.
  - **Done 2026-09-16: sync now warns about a collection folder with no
    matching collection row.** Real gap found live: `sync_profile_
    collections()` only ever iterated existing DB collections against
    their own folders - never the reverse. A folder dropped under
    `collection/` without running "Create collection" first was
    completely invisible to sync: no error, no warning, its files just
    silently never got imported. Confirmed live against a test profile
    whose `Notes`/`help` folders sat fully populated on disk but unsynced
    - a RAG query confidently reported "no info" on content that was
    right there in the file. New `profile_collection_root_dir()`
    (`rag_db.hpp`/`.cpp`, mirrors the existing `profile_chat_logs_dir()`)
    plus `RAG_SYNC_STATS::orphan_folders` (`rag_sync.hpp`) -
    `sync_profile_collections()` now also scans the profile's `collection/`
    root and reports any subfolder with no matching collection
    (case-insensitively, via `db.find_collection()`, so it doesn't create
    or touch anything - deciding to create a collection stays a deliberate
    manual action). `rag_admin`'s "Update database" and `rag_tool`'s
    periodic sync status line both surface it. Verified live: created a
    throwaway orphan folder, confirmed the warning named it and only it,
    then removed the test folder.
  - **Done 2026-09-16: filtered out low-information chunks that were
    outranking real content, plus a "Force resync" to apply the change to
    already-imported data.** Real live finding, on `ron`'s actual
    database, not a synthetic test: `rag_search` for "automotive" ranked a
    `conversations` chunk at 0.62 - pure repeated boilerplate ("that's a
    bad taste in the matrix... something's fked up with that remote end."
    repeated 4x, a leftover from an earlier remote-tool-reconnect failure
    loop) - *ahead* of `car_maintenance.txt`'s genuine, on-topic content
    at 0.56. New `is_low_information_chunk()` (`rag_chunk.hpp`/`.cpp`)
    flags a chunk whose distinct-word ratio falls below 0.45 (calibrated
    against real data: legitimate notes/conversation chunks measured
    0.58-0.94, the offending chunk measured 0.26), with a 20-word floor so
    a short chunk isn't falsely flagged on ratio noise. Wired into
    `sync_collection()` (`rag_sync.cpp`) before embedding, so a flagged
    chunk is never even stored.
    - **Doesn't help already-imported data on its own** - the normal
      unchanged-content-hash skip means an existing document never gets
      re-chunked just because the chunking *logic* changed, only when its
      source file does. New `force` parameter threaded through
      `sync_collection()`/`sync_profile_collections()` (default `false`,
      so `rag_tool`'s automatic background sync is entirely unaffected)
      bypasses that skip - re-chunks and re-embeds every document
      regardless. New `rag_admin` menu option "10) Force resync (rebuild
      everything, even unchanged)", with a confirmation prompt since it's
      a bigger operation than a normal sync.
    - Verified on a **disposable copy** of `ron`'s real database first
      (never production directly): confirmed the specific offending chunk
      was gone, and that a specific query ("tire rotation schedule") now
      correctly lands `car_maintenance.txt` at the top, clearly relevant.
      Applied live afterward via the new menu option, then reconfirmed
      directly against the database (not just trusting the tool's own
      report): `conversations` 952 -> 901 chunks, the specific offending
      document down to 2 chunks from 5.
    - **Only closes the clear-cut anomaly, not the deeper volume-imbalance
      effect** - `conversations` still has ~75x `Notes`' chunk count
      (901 vs. 12), so a vague single-word query ("automotive" alone,
      with no specific phrase to match) still leans toward `conversations`
      purely on volume, even with the anomaly gone; a specific phrase
      ("tire rotation schedule") now works cleanly. A second option was
      discussed and deliberately deferred, not built: collection-aware
      tie-breaking at query time (prefer `Notes`/`help` over
      `conversations` when scores are close).
- **Tools rework - mostly done now** (started 2026-08-21). Pulled every
  `TOOL_*` class out of `olla.h`/`olla.cpp` into their own `tools.h`/
  `tools.cpp`; gave every tool the same `configure`/`register_tool`/`check`/
  `monitor_tool` shape via an abstract `TOOL_BASE`. `ollama_system` reaching
  `CLASS_SYSTEM` was resolved 2026-08-24 (a nullable `CLASS_SYSTEM*` threaded
  through `process()` -> `handle_instance_tools()` -> `dispatch_tool_call()`
  -> each tool's `check()`/`monitor_tool()` - null for sidetrack's background
  thread and task-runner automation instances, which have no business
  touching the real one).
  - **Done 2026-08-27: `tools_list` moved off `ollama_system` entirely.**
    Used to be a member, populated once in the constructor. Now every
    `open()`/`send()`/`process()`/`dispatch_tool_call()`/
    `handle_instance_tools()`/`integrate_tool_result()` takes it as a
    reference parameter instead - cascaded into `TOOL_BASE::check()`/
    `monitor_tool()` and every concrete override (`tools.cpp`,
    `remote_tools.cpp`), since several `handle_tool()`s call
    `chat.send()`/`chat.integrate_tool_result()` internally. Each isolated
    instance (main chat, `SIDETRACK_CLASS`'s own member, each task-runner
    automation instance, `consolidate()`'s local client) owns its own real
    `tools_list`, populated via the new free function
    `populate_default_tools()` (olla.h/.cpp) - no more nullable-tools_list
    problem the way a `CLASS_SYSTEM`-owned version would have had (see the
    design discussion this came from if reviving that idea - the real
    blocker was sidetrack/task-runner needing real tools but no safe
    `CLASS_SYSTEM`, not a technical one). Remote tools still only ever
    register onto main chat's `tools_list` (`main.cpp`) - task-runner
    automation instances can see them too now (2026-09-02, see the
    task-runner rewrite entry below); sidetrack still can't, deliberately
    (see its own entry's data-race/single-connection concern).
  - **Done 2026-08-27: `TOOL_PERMISSIONS_CLASS` dropped entirely**, not
    redone - confirmed genuinely dead weight first: every flag was already
    hardcoded `true` (`main.cpp`), and remote tools (the majority of what's
    actually used) never checked it at all. Removed the class
    (`tools_helper.h`), the member on `ollama_system`/`TASK_SIMPLE`, and
    every gate check in `tools.cpp`.
  - **Done 2026-09-02: the task-runner display bug below.**
  - General polish pass over the existing tool set (Hue lights, timers, web
    search, task runner) beyond the structural rework itself.
  - **Done 2026-09-15: remote-tool communication moved to its own thread,
    `TOOL_WORKER_CLASS` (`source/tool_worker.h`/`.cpp`).** The real bug this
    fixed wasn't a crash - remote-tool results/events arriving while main's
    own thread was busy (streaming a response, blocked in a task-runner
    script) used to just sit unpolled until the next `process()` tick got
    around to them, since the old dispatch/monitor loop
    (`ollama_system::dispatch_tool_call()`/`TOOL_REMOTE::monitor_tool()`,
    `tools.cpp`/`remote_tools.cpp`) only ever ran inline on that same
    thread. Modeled directly on `IO_WORKER_CLASS` (`io_worker.h`/`.cpp`):
    its own background thread, the same INTERUPTED/PROCESSING atomics
    rendezvous for cross-thread handoff (no mutex over the worker's own
    state - `set_identity()`/`put_pending_call()`/`get_pending_result()`/
    `get_pending_event()`/`get_registered_tool_defs()` each do their own
    short wait-then-touch, mirroring `exchange()`'s shape), and no global
    state - every function takes what it needs as a parameter, same as the
    rest of this rework.
    - **`TOOL_REMOTE` gained a non-blocking `poll_communications()`**
      (`remote_tools.h`/`.cpp`), driven purely by `pending_calls`/
      `pending_results`/`pending_events` vectors with no `chat`/`comms`
      dependency at all - added alongside the old blocking `check()`/
      `monitor_tool()` rather than replacing them (both still compile and
      still work; nothing currently calls them outside sidetrack's own
      historical path, kept rather than deleted per this project's usual
      caution around code real remote tools - clock/hue/presence/rag -
      still depend on being correct).
    - **One unified call-timeout** (`CALL_TIMEOUT_SECONDS = 300`,
      `call_deadlines` tracked by call_id) covers both a call nothing ever
      claims and a call claimed but abandoned - previously two different
      failure shapes with no single mechanism catching both.
    - **One unified tool-advertisement registry**
      (`registered_tool_defs`/`manual_tool_defs`), rebuilt every tick from
      whatever's actually connected plus the built-ins - `send()`
      (`olla.cpp`) now reads only from `tool_worker->get_registered_tool_defs()`
      instead of separately walking `tools_list`. Built-ins are seeded once
      via `register_local_tools()`, reusing each real tool instance's own
      `register_tool()` (no schema duplicated anywhere).
    - **Built-ins (`TOOL_SET_THINKING_MODE`/`TOOL_WEB_SEARCH`/
      `TOOL_DELEGATOR`/`TOOL_TASK_RUNNER`) still dispatch inline on main's
      own thread**, through the same `tools_list`+`check()`-loop dispatcher
      as before - deliberately not folded into tool_worker's queue, since
      they have real reasons to run on main's thread (e.g. `TOOL_DELEGATOR`/
      `TOOL_TASK_RUNNER` spawning their own sub-agent `ollama_system`
      instances). `dispatch_tool_call()` tries the built-in loop first,
      falling through to `tool_worker->put_pending_call()` only if nothing
      claimed it. This required threading a nullable `TOOL_WORKER_CLASS*`
      all the way into `TOOL_BASE`'s own virtual interface
      (`check()`/`monitor_tool()`, not just `dispatch_tool_call()`'s level)
      - needed once a running task-runner script's own sub-instance can
      itself call another task/delegator, which needs real access to
      `tool_worker` too, not `nullptr` (same nullable-pointer convention
      `CLASS_SYSTEM*` already uses, and the same kind of deliberate
      exception to it sidetrack's second-guess review already has).
    - **`tools_list_mutex` removed entirely** (was guarding 3 sites,
      see the 2026-09-05 race-crash entry below) - now genuinely dead, since
      tool_worker's own rendezvous is what actually prevents concurrent
      access to shared tool state, not a mutex over `tools_list` itself.
    - Live-verified end-to-end against real profiles/real remote tools
      (clock, hue, presence, rag) before this landed - registration,
      non-blocking servicing, timeout, event routing, and built-in dispatch
      all confirmed via `debug_full_history.txt`, not just a clean compile.
    - **Known, deliberately deferred, not designed yet**: `pending_events`/
      `pending_results` have no correlation to "which conversation" is
      waiting on them, so whichever `ollama_system::process()` call reaches
      them first (often a blocked sub-agent's own fast inner loop) drains
      them - a pre-existing characteristic (the old `monitor_tool()` had the
      same race), not a regression. Plan is script-defined behavior for an
      out-of-script tool event/result, not yet designed.
  - **Done 2026-09-16: `TOOL_WEB_SEARCH` curl timeout tuning + honest
    failure framing.** Real, live-caught bug: `web_search`/
    `fetch_website_content` return "Error: libcurl failed (...)" whenever
    curl's own timeout fires - confirmed from `debug_full_history.txt`, a
    real SF-weather search timed out at exactly 10.02s against
    serpapi.com, matching the old hardcoded `CURLOPT_TIMEOUT, 10L` to the
    millisecond. Considered (and rejected) making the tool a remote tool
    instead, on the theory async would fix it - it wouldn't: curl's own
    clock runs the same either way, moving the wait to another thread
    doesn't make serpapi answer faster, and it would've been a whole new
    subsystem (own process, own PROTOCOL.md registration, its own "is it
    even running" failure mode) to fix a value that just needed tuning.
    - **`perform_actual_search()`/`fetch_url_content()`'s duplicated curl
      setup collapsed into one new private helper, `curl_get()`**
      (`tools.h`/`.cpp`) - timeout raised from 10s/15s to 20s/25s, a new
      separate `CURLOPT_CONNECTTIMEOUT` (5s) so a slow DNS/TLS handshake
      can't eat the whole budget before the real request starts, one
      retry gated specifically on `CURLE_OPERATION_TIMEDOUT` (a bad
      URL/host-not-found won't succeed on a blind retry, so those still
      fail immediately), and `CURLOPT_ERRORBUFFER` for the specific
      failure detail beyond `curl_easy_strerror()`'s generic category.
    - **Honest failure framing, found from a different live gap**:
      `integrate_tool_result()`'s default `[DIRECTOR_NOTE]` framing
      ("report this real result... without changing the facts") reads
      identically whether the tool succeeded or not, so a raw curl error
      used to get narrated with the same instructions as a real answer.
      `perform_actual_search()`/`fetch_url_content()` now return
      `std::pair<bool, std::string>` instead of a bare string, so
      `handle_tool()` can tell success from failure directly rather than
      guessing from an "Error:" prefix, and passes a distinct
      `Special_Instruction` on failure telling the model plainly it's not
      real data and to explain what went wrong in its own words - no
      error-code translation table needed, the model handles that fine on
      its own once it knows it's looking at a failure. Reuses
      `integrate_tool_result()`'s existing `Special_Instruction` parameter
      (same mechanism `rag_get_document` already uses for its own
      verbatim-relay case) rather than touching the shared function itself
      - every other tool is unaffected.
    - Verified live, twice: a non-routable IP (`http://10.255.255.1`) hit
      the real timeout+retry path and got "That URL didn't respond. The
      connection timed out, so it's either down or blocked." - exactly the
      intended honest framing. A fake domain
      (`this-domain-does-not-exist-asdkjh123.com`) turned out to test
      something else entirely - the model declined to even call the tool
      ("I don't have permission to visit external sites without a valid
      reason"), a hallucinated restriction that doesn't exist anywhere in
      the code, not something this fix touches or could fix.
  - **Done 2026-09-17: a persistent keyboard-state bug, and a real per-line
    delay mechanism for task-runner scripts, both found via live use.**
    - **Enter-keypress silently dropped in a fast burst - real bug, not a
      tmux artifact.** `KEYBOARD_INPUT::keyboard_input()` (`user_io.cpp`)
      used to track "was the last processed byte also Enter-class" as a
      class member (`last_char_was_enter`), meant only to stop a genuine
      `\r\n` pair (two bytes, one keypress) from double-submitting. Bug:
      being a class member, it persisted across completely unrelated
      keypress events, not just within one physical Enter's own byte pair
      - submitting a real message (ending in Enter) left it `true`, and the
      *next*, entirely separate Enter (e.g. a `[PAUSE]` prompt's "press
      Enter to continue") got silently swallowed, needing a second press to
      register. Fixed by making it a local variable inside
      `keyboard_input()`, reset fresh every call - a genuine `\r\n` pair
      still arrives and drains together in one call, but a later, distinct
      keypress no longer inherits stale state from an unrelated earlier one.
    - **`TASK_SIMPLE::delay_tool_returns` (default `true`) + a new
      `[WAIT_FOR_RESULT]` script command**, `tools_helper.h`/`.cpp` and
      `TOOL_TASK_RUNNER::handle_tool()`'s own while loop (`tools.cpp`) -
      see the entry above (2026-09-16, tool_worker rewrite) for the
      out-of-script routing race this is the first real fix for. While a
      script runs with `delay_tool_returns` set, its own
      `instance.process()` calls stop draining `tool_worker`'s pending
      results/events entirely (drained manually into local
      `held_results`/`held_events` instead, right before that same call, so
      nothing is lost - just not narrated live through the script's own
      throwaway context/persona) - everything held gets replayed on
      `instance` once the script's own command list finishes, right before
      its final report. A held event's follow-up action goes onto `chat`'s
      own `pending_tool_calls`, not `instance`'s - confirmed via
      `process()`'s own PART 2 comment (`olla.cpp`) that a background task
      instance gets `tool_worker` forced to `nullptr` on every tick once
      it's marked complete, so anything still sitting in `instance`'s own
      queue by then could never actually reach a real tool.
      `[WAIT_FOR_RESULT]` is the opt-in escape hatch for a specific line
      that needs its answer *now* instead of at the end (new
      `SCRIPT_STATE::WAIT_TOOL_RESULT`, `tools_task_script.h`/`.cpp` -
      `advance_script_state()`'s own case for it is a no-op, resolved
      entirely in `handle_tool()`'s loop, so `tools_task_script.*` never
      needs to know `held_results` exists at all).
      - **First implementation attempt reintroduced the exact CPU-pegging
        bug this session's own tool_worker rewrite had already hit once**
        (see the 2026-09-14/15 entry) - `TOOL_TASK_RUNNER::handle_tool()`'s
        while loop turned out to have *no pacing of its own at all*, ever;
        it was silently leaning on `tool_worker`'s own atomics-rendezvous
        wait (inside `instance.process()`'s old draining call) as an
        accidental throttle. Skipping that draining call removed the only
        thing keeping the loop from spinning as fast as the CPU allowed -
        confirmed live (one core pegged at 100% the whole time a script
        ran). Fixed with a plain, explicit `sleep_for(20ms)` at the bottom
        of the loop, matching `tool_worker`'s/`io_worker`'s own cadence -
        first case found this session of two *different* features
        independently uncovering the same "this loop has always
        implicitly depended on someone else's side effect for its own
        pacing" fragility.
      - **`[WAIT_FOR_RESULT]`'s own first two implementations were both
        wrong, both found and fixed via live testing against the exact
        race they were meant to solve** (a 30-second timer set earlier in
        `system_test.task`, deliberately timed to still be running when
        the script reaches "what time is it?"): (1) naively taking
        `held_results.front()` grabbed an *earlier*, unrelated command's
        own still-unclaimed result (e.g. "turn off all the lights"'
        confirmation) instead of the clock's answer - fixed by capturing
        how many results were already queued before the wait started
        (`wait_baseline_results`) and only accepting something arriving
        *past* that point, leaving the stale backlog untouched for the
        normal end-of-script replay. (2) That baseline was still captured
        too late - at the moment `[WAIT_FOR_RESULT]` itself is reached,
        which can be several ticks after the triggering command's own
        dispatch - so a fast-answering tool's real result (a local clock,
        answering in about a second) could already be sitting in the queue
        by the time the marker line was reached, getting wrongly folded
        into "already there" instead of recognized as the answer. Fixed by
        capturing the baseline at the one tick `EXECUTE_COMMAND` actually
        runs (inherently transient, always moving straight to
        `WAIT_RESPONSE`) - the exact instant the triggering command's own
        request goes out, not whenever the script happens to reach the
        marker afterward. Separately, checking `held_events` in this same
        wait was *also* wrong even before that timing fix - a completely
        unrelated background event (that same 30-second timer's own
        expiry, unprompted, mid-wait) satisfied the wait instead of the
        clock's real answer, confirmed live. An event is by definition
        unsolicited, never a direct response to anything a script line
        asked for, so `[WAIT_FOR_RESULT]` now only ever watches
        `held_results` - an event landing during the wait just joins the
        normal backlog instead.
      - **Considered and explicitly rejected**: matching a held result to
        its triggering command by the call's own id, instead of by timing/
        position - more robust in principle (sidesteps every race above by
        construction), but the id isn't visible from outside
        `ollama_system::process()`/`dispatch_tool_call()` without touching
        them, which would have broken this feature's own scope (confined
        entirely to `tools.cpp`/`tools_task_script.cpp`, deliberately, per
        the isolation `tools_task_script.*`'s own functions already have).
        Chose to keep the isolation and accept the more intricate
        timing-based correlation instead - a real, acknowledged trade-off,
        not an oversight. Revisit if more edge cases turn up.
    - Both applied to `system_test.task` and live-tested against real
      `ron`/`claude` profile runs, not just compiled.

## Session & model behavior

- **Model repeatedly fails to make use of its own successful tool results
  within the same conversation - observed 2026-09-10, not investigated,
  no fix attempted.** Three independent live instances via `tools/rag/`
  testing (see its TODO entry above for the full detail): (1) a
  `rag_search_documents` call returning 10 real results, one genuinely
  relevant but ranked #4 - the model reported only 6 of the 10, silently
  dropping that one and 3 others; (2) a `rag_search` result that
  genuinely contained the answer (ranked #3 of 5) - the model's answer
  opened with "nothin' on that in the notes" anyway; (3) `rag_get_document`
  successfully returning a real document's full content *twice* in one
  session - the model's final summary a few turns later claimed "no
  [x] info in that file," ignoring both successful retrievals. In all
  three, the *data* was correct and delivered correctly - the model just
  didn't reliably use or report what it already had.
  - Leading hypothesis, not confirmed: `sidetrack.cpp`'s background
    `sidetrack-second-guess`/`sidetrack-consolidate` passes (seen live in
    `debug_full_history.txt`) review and compact history - if one ran
    between a successful retrieval and a later summary, it may be
    compacting away the detail that a specific call succeeded while
    keeping nearby failed attempts. Checkable but not yet checked -
    would mean reading `sidetrack.cpp`'s actual consolidation logic, not
    a quick look.
  - Alternative, equally plausible: plain LLM unreliability synthesizing
    across a long conversation with several tool calls and real errors
    interspersed - not fixable by engineering anything, a model
    limitation, not a bug.
  - Deliberately not chased further for now - it hasn't broken anything
    `tools/rag/` built (every result was still fetched/stored/searched
    correctly), it's broken the model's *summary* of what was built. If
    pursued, treat as its own separate investigation into
    `sidetrack.cpp`, not part of the RAG work.
  - **A sharper, related instance found live 2026-09-16** - not "failing
    to use" a result, but confabulating an entirely fake one. Asked to
    search notes for automotive content, the model got back 10 real
    `rag_search_documents` results (mostly irrelevant `conversations`
    noise - see the RAG entry's low-information-chunk fix above) and,
    instead of relaying them, replied with a "# Tools Used Summary"
    listing `check_presence`/`set_hue_light`/`manage_hue_scenes`/
    `consult_expert` - **none of which were called that turn**. Every one
    of those was mentioned somewhere *inside* the retrieved historical
    chat excerpts (an old conversation about lights/presence/scenes, an
    old "why is the sky blue" joke). Not the already-known "acted on a
    quoted command" risk (the 2026-09-10 mitigation, `rag_tool.cpp`'s
    "historical, don't act on it" note, is working as intended here -
    nothing got *executed*) - a different failure mode: it mistook quoted
    history for a report of its own current actions and answered a
    fabricated question instead of the real one. `integrate_tool_result()`
    's `[DIRECTOR_NOTE]` prompt (`olla.cpp:191-205`) and `rag_tool`'s
    historical-content note (`rag_tool.cpp:213-225`) both say "don't act
    on this" but neither says "this isn't a report of what you just did."
    Likely compounded by the same volume issue as the RAG ranking bug
    above - a wall of transcript-shaped, tool-action-sounding text is
    exactly the setup for this. **Deferred deliberately**: agreed to fix
    the RAG ranking issue first (less noise reaching the model in the
    first place) and re-evaluate whether this still reproduces before
    deciding whether the historical-content note also needs hardening
    (e.g. explicitly disclaiming "not a report of your own actions") -
    not yet revisited.
- **Repeat-bug root cause found and fixed 2026-08-27, awaiting real-world
  confirmation** - full detail in the `olli-time-repeat-bug` memory entry
  (not duplicated here), short version: `SIDETRACK_CHAT_INSTANCE` was
  silently inheriting `LOAD_SAVE_HISTORY_ON_DISK=true` and the real profile
  directory from `chat.PROPS` (`SIDETRACK_CLASS::create()`), and unlike
  every other secondary `ollama_system` instance, never went through the
  `open(Properties)` overload that forces that off. Every completed
  second-guess review tick was auto-saving `SIDETRACK_CHAT_INSTANCE`'s own
  private, in-progress scratch history straight over the shared
  `history.json`, bypassing the actual fold-or-discard decision entirely -
  confirmed directly (a fold correctly skipped in memory still showed up
  duplicated on disk). Fixed by forcing `LOAD_SAVE_HISTORY_ON_DISK=false` on
  that instance (`sidetrack.cpp`). The word-overlap fold guard from the
  2026-08-26 entry (see memory) was also re-implemented - it was never
  actually committed to git, had to be rewritten from scratch - and now
  works correctly since it isn't racing the disk-write bug anymore. Tested
  clean across 3 repro attempts of the original catchphrase-lock pattern.
  `repeat_penalty` (below) is unchanged/still in place, no isolated evidence
  either way on its own contribution. **Not yet confirmed against the
  original real-world symptom** - several past fixes measurably worked for
  what they targeted without ending the actual complaint, so treat this as
  strong-but-unconfirmed until it survives normal use.
- **`repeat_penalty` added 2026-08-26, still in place, still not isolated-
  tested** - `OLLAMA_SYSTEM_PROPERTIES::repeat_penalty` (olla.h, default
  `1.3` vs. Ollama's own bare default of ~1.1 when the option is omitted)
  is sent as `options.repeat_penalty` on every request
  (`ollama_system::send()`, olla.cpp). Added to test a real finding: a raw
  wire-level capture showed the model's *primary* response locking onto a
  short phrase and repeating it verbatim across several unrelated follow-up
  turns, independent of sidetrack's review. Untouched during the 2026-08-27
  fix above, so no data yet on whether it's pulling its own weight
  independent of the disk-write bug fix.
- **Presence tool: fixed 2026-08-27** - both known issues resolved and
  live-tested. (1) `handle_identity()`'s `last_fired_state` reset (found
  2026-08-26, reverted that session, reapplied now) is now guarded on the
  profile actually changing, not fired on every reconnect. (2) Detection
  logic (`combine_states()`, presence.cpp) changed from AND/AND (both
  backends must agree for either HOME or AWAY) to OR/AND: HOME fires as
  soon as *either* Bluetooth or Wi-Fi independently debounces to HOME
  (quick to notice someone's back), AWAY still requires *both* to agree
  (conservative about declaring the house empty - one flaky backend miss
  shouldn't read as "left"). Confirmed live: Bluetooth alone pushed Combined
  to HOME while Wi-Fi was still debouncing, and a later Bluetooth miss
  didn't flip Combined off HOME since Wi-Fi still had it.
  - **Two more real bugs found and fixed 2026-08-28, live-tested against
    the user's own real phone/home setup** (root-caused from `ron`'s
    `debug_full_history.txt`, which showed rapid home/away flapping
    followed by a permanently jammed `check_presence` - see the
    `tool_calls_this_turn` entry below for the second half of that
    symptom). (1) **Debounce was symmetric, should only ever have applied
    to the disconnect side** - `BackendTracker::record()` required
    `home_debounce_hits` consecutive hits before flipping a backend to
    HOME, same as AWAY's miss-count. A real detection can't be a false
    positive (nothing responds to an `l2ping`/answers an ARP probe from
    empty air), so debouncing HOME only delayed genuine arrivals and let
    the two backends disagree long enough to flap. Bluetooth already had
    an ad-hoc single-hit-HOME exception (`bt_tracker.record(bt_present, 1,
    ...)`) with a comment explaining why; Wi-Fi didn't. Fixed by making
    HOME unconditional-on-one-hit for *both* backends (removed
    `home_debounce_hits` from `PresenceSettings` entirely - fully dead
    once both backends work the same way) and leaving AWAY's
    `away_debounce_misses` debounce as the only debounce that exists now,
    still per-backend, still required from both backends independently
    (`combine_states()`, unchanged) before AWAY fires overall. (2)
    **Startup identity race, not occasional - guaranteed on every single
    connect.** `last_poll` starts at `time_point{}` (epoch), so the very
    first poll tick always fires before there's been time for even a
    localhost round trip to olli and back for the "identity" reply - that
    first poll ran under the shared/no-profile settings, reported the
    event as "Someone" (not the real profile name, no configured action)
    with whatever real signal it found, then fired a SECOND, duplicate
    event once identity actually arrived and `profile_changed` reset
    `last_fired_state`. Fixed with a new `identity_received` bool (false
    until `handle_identity()` sets it, cleared again in
    `reset_to_default_profile()` on disconnect) gating the transition-fire
    block in `main()`'s poll loop. Confirmed on a real restart: exactly
    one correctly-attributed event now, no "Someone" duplicate.
- **`tool_calls_this_turn` never reset for a background-pushed event, so it
  eventually jammed every future tool call for the rest of the session -
  found and fixed 2026-08-28.** The other half of the presence-flapping
  symptom above: `dispatch_tool_call()` (`tools.cpp`) caps tool calls at
  `PROPS.max_tool_calls_per_turn` (4) per "turn," where a turn's boundary
  is defined as "since the last `role=="user"` `send()`" (`olla.cpp`).
  That definition only accounted for a real user message or a task-runner's
  next scripted command - it didn't account for a pushed remote-tool
  `event` (`TOOL_REMOTE::monitor_tool()`, `remote_tools.cpp` - a presence
  transition, a timer expiring), which is just as much a fresh,
  externally-initiated topic as either of those, but shared the same
  never-reset counter. An idle session accumulates this count across every
  unrelated background event it ever receives, and once four had gone by
  (trivial for a flapping sensor), every subsequent tool call - including
  a completely unrelated, legitimate `check_presence` - started getting
  silently rejected with "Too many tool calls this turn," for the rest of
  the session, with no recovery short of a real user message. Fixed by
  resetting `tool_calls_this_turn = 0` at the top of the `event` branch in
  `TOOL_REMOTE::monitor_tool()`, before `integrate_tool_result()` runs -
  the original per-event runaway-chain guard (the actual bug it was built
  for - see `tool_calls_this_turn`'s own comment in `olla.h`) is untouched,
  since the model chaining tool call after tool call off its own
  DIRECTOR_NOTE reply to one event still runs through `dispatch_tool_call()`
  and still hits the cap within that single event's chain. Confirmed live
  against `ron`'s real airplane-mode test: zero cap errors on either
  transition.
- **`debug_full_history.txt`'s per-line format standardized 2026-08-28** -
  builds on the instance-labeling capability from 2026-08-27 below.
  `debug_log_message()`/`debug_log_instance_event()` (`helper_olli.cpp`)
  now both funnel through one shared `write_record()`, so every entry -
  message or instance created/closed marker, from any instance - gets the
  identical shape: a `=== <instance_label> / <role-or-EVENT> ===` header, a
  millisecond timestamp, a `Content:` line, and a closing rule
  (`------------------------------------`, matching `history_write()`'s
  own existing rule-line convention in `olla.cpp` rather than inventing a
  second style). Fixes a real readability problem the old one-line format
  had: multi-line content (a DIRECTOR_NOTE, or `sidetrack-consolidate`'s
  own summarization prompt, which quotes older `[role]: content` verbatim)
  used to be visually indistinguishable from a real per-message header on
  the line right above or below it - confirmed as a genuine source of
  confusion while reading a real session's log during the presence-bug
  investigation above.
- **Sidetrack rewrite: a first attempt was made and reverted 2026-08-28 -
  nothing kept, but worth knowing before trying again.** Wrote a
  `SIDETRACK_CLASS_V2` skeleton (`sidetrack.h`/`.cpp`, currently commented
  out) dropping the background-thread design entirely, and started moving
  `COMMS` off `ollama_system` as an owned member toward `main.cpp` owning
  the one real instance instead (in the spirit of `tools_list`'s existing
  move to a reference parameter - see the tools rework entry above) -
  including dropping `COMMS::audio` on the theory that audio should only
  ever be touched by `IO_WORKER_CLASS::thread_main()`, not carried on
  `COMMS` at all. Both changes were left half-wired (`ollama_system`'s
  many internal `comms.*` call sites in `olla.cpp` were never updated to
  match, so it didn't compile) and were reverted back to the pre-attempt
  state (`git restore`) rather than pushed further, after finding enough
  else "messed up" mid-edit to want a clean restart. Whether `COMMS`
  should move off `ollama_system` the way `tools_list` did is still an
  open, reasonable-sounding direction - it just wasn't carried through far
  enough this attempt to know if it's right. Next attempt should decide
  that up front rather than discovering it mid-rewrite: does every
  `ollama_system` method that touches `comms` today (`log()`,
  `write_to_tts()`, `input()`, `send()`'s streaming loop,
  `spawn_background_task()`) take it as a threaded-through reference
  parameter (matches `tools_list`'s precedent exactly, but touches a lot of
  signatures), or does `ollama_system` keep a `COMMS*` pointer member set
  once (mirrors how `COMMS::audio` itself already worked, far smaller
  diff)?
- **Sidetrack is planned for a rewrite - context to carry forward.** Decided
  2026-08-27, during the repeat-bug investigation above. Relevant going in:
  - The disk-write bug and fold-guard fix above are real, confirmed, and
    worth keeping regardless of when/how the rewrite happens - don't
    rediscover them from scratch.
  - A new debug-logging capability landed the same day, built specifically
    to make sessions like this legible: `debug_full_history.txt`
    (`debug_log_message()`/`debug_log_instance_event()`, `helper_olli.h`/
    `.cpp`) now tags every line with which `ollama_system` instance
    produced it (`ollama_system::debug_label`, olla.h - "chat",
    "sidetrack-review", "sidetrack-consolidate", "task-runner:<intent
    phrase>") and brackets each instance's lifetime with an instance
    created/closed marker. Previously every instance's output was
    interleaved and indistinguishable in that file. Use this first when
    investigating sidetrack behavior for the rewrite - it should make it
    much easier to see exactly what the review pass sent/received without
    cross-referencing timestamps or guessing from content alone. **Format
    standardized further 2026-08-28** - see its own entry above
    (`write_record()`, `helper_olli.cpp`) for the ruled-header/timestamp/
    `Content:` shape every entry now shares.
  - Explored giving sidetrack's review real access to the main `tools_list`
    (so it could actually execute a tool call it decides is warranted, not
    just comment) - backed out of before implementing anything. Two real
    problems, not just one: sharing the same `std::vector` across sidetrack's
    background thread and the main thread risks a real data race (a
    `push_back` from a new remote-tool registration could reallocate the
    buffer mid-iteration on the other thread); and remote tools like `hue`
    maintain exactly one blocking, non-multiplexed connection - we already
    saw a single thread issuing two overlapping calls produce a corrupted
    "unexpected response from remote tool" mismatch, so two threads doing
    it would only make that worse, not new but more frequent. Whatever the
    rewrite does here, this needs a real answer, not just wiring the
    reference through.
  - The user found a separate, distinct problem in the second-guess routine
    while testing 2026-08-27 (not detailed here - flagged as needing more
    thought before the rewrite, not written up yet). Ask before assuming
    it's the same class of issue as anything above.
  - Jump instances (`jump_input()`'s "I'm home."/"I'm leaving."/etc.
    phrase-triggered Hue-scene block, olla.cpp) were removed entirely
    2026-08-27, along with `TOOL_PERMISSIONS_CLASS` (see the tools rework
    entry above) - neither was ever actually used. `jump_input()` itself
    stays, now handling only "bye"/"quit"/"Goodbye." exit phrases.
- **Pre-load the model at startup** - right now the model only loads on the
  first message; see if Ollama's keep-alive/preload mechanism (an empty
  `/api/chat` request, or similar) can warm it up during olli's own startup
  instead, so the first real message doesn't eat the load time.
- **Actively save chat history through the session** - make sure history is
  reliably persisted as the session goes, not just on the periodic
  size-changed check in `ollama_system::process()`.
- **Investigate concurrent sessions** - what actually happens to Voca and
  Lira/TTS if one olli session is already running and a second one starts?
  We hit real contention this session (a second instance hung waiting on the
  mic) - worth understanding and documenting properly, maybe guarding
  against it explicitly.
- **Unexplained crash, seen twice now** - same shape both times: normal
  usage, then a long idle stretch (hours, in a detached `screen` session),
  then a brief interaction, then the process is just gone - no error
  visible (the `screen` window itself closes when its process exits, and
  neither time left a core dump - `ulimit -c` is 0 by default here). No
  confirmed root cause. Investigated 2026-08-23 from the surviving
  `history.json`/`chat_log.txt` of the second occurrence: found and fixed
  one real latent bug while looking (`curl_global_init()` was never called
  anywhere - `TOOL_WEB_SEARCH`/`TOOL_HUE`, tools.cpp/tools_helper.cpp, both
  call `curl_easy_init()` directly, which makes libcurl do its own lazy
  global init on first use - libcurl's own docs say that path isn't thread-
  safe. Now called once in `main()` before any thread that could touch curl
  spawns), but couldn't confirm it's actually what caused either crash - the
  timing in both cases doesn't obviously line up with two threads' first
  curl call racing. If it happens a third time: enable core dumps first
  (`ulimit -c unlimited` before launching, or a persistent
  `/etc/security/limits.conf` entry) so there's an actual stack trace to
  work from instead of just the conversation log.
  - **Mitigated 2026-08-23**: `main()` (main.cpp) is now a crash supervisor -
    the actual program body moved to `main_process()`, wrapped in a top-level
    try/catch (converts an uncaught C++ exception into a clean logged return
    instead of an uncatchable `std::terminate()`/`SIGABRT`), and `main()`
    `fork()`+`execv()`s it as a child, restarting on any abnormal exit
    (crashed or non-zero return) rather than a clean one. `execv()`
    specifically, not a plain `fork()` or function call - a genuinely fresh
    process image each time, so a crash caused by memory corruption doesn't
    ride along into the "fresh" restart. `RLIMIT_CORE` is raised once in the
    supervisor (inherited across `execv()`) if it was 0, so a crash finally
    leaves a real core file without needing to remember `ulimit -c
    unlimited` by hand. Crash-loop protection: gives up after 3 restarts
    within 30s rather than spinning forever, with a clear message. Doesn't
    fix the underlying crash (still not diagnosed) - just stops it from
    silently ending the session, and a `--crash-restart` marker makes a
    recovery visible in the chat log (`[System] Recovered from a previous
    crash - starting fresh.`) instead of invisible. A `--debug-crash` flag
    (deliberately segfaults 5s into a real run, undocumented in
    `--help`) exists to test this without waiting for a real crash - tested
    the crash-loop-and-give-up path for real already (this sandbox has no
    real TTY, so ncurses' own fatal exit on a bad `$TERM` triggered it
    naturally: 3 clean restarts, each with a genuinely fresh re-init
    - settings/audio/whisper all reloading from scratch - then a correct
    give-up). The terminal (raw mode / ncurses alt-screen) is NOT restored
    by the supervisor if a crash leaves it in a bad state - known,
    deliberately deprioritized (finding the actual bug matters more).
    Confirmed with the user's own real `--debug-crash` run (2026-08-23):
    crashed, restarted, crashed, restarted, gave up correctly on the 3rd.
    Also found: `RLIMIT_CORE` alone isn't enough on this machine - Ubuntu's
    `apport` (the actual `core_pattern` handler, confirmed active and
    otherwise working) silently drops crashes from any binary that isn't
    from an installed package unless `unpackaged=true` is set, so a locally-
    built binary like `olli` produces no `/var/crash/` entry at all by
    default. Rather than depend on that (system-specific, not something
    olli controls), the supervisor now also writes its own persistent
    `crash_log.txt` in the profile's `olli_files_<name>/` directory directly
    - durable regardless of terminal/screen state or OS crash-reporting
    config, which core dumps and `std::cerr` messages both are not.
  - **Still unexplained as of 2026-09-17** - kept recurring this week
    (`ron`'s `crash_log.txt`: 3x on 2026-09-13, 2026-09-16 17:12,
    2026-09-17 00:47, and twice back-to-back at 01:29:39, which is what
    actually took olli down overnight - it sat dead until manually
    restarted ~2.5 hours later since the third auto-restart attempt never
    got logged as a further crash, so something outside olli itself must
    have relaunched it). All of these are `SIGABRT` (signal 6), not
    `SIGSEGV` - consistent with glibc detecting heap corruption
    (double-free / invalid pointer) or a hard assert, not a slow leak.
    Still no stack trace, since apport's unpackaged-binary gap (above)
    was never actually worked around.
  - **Backtraces added 2026-09-17**: `main()` now installs a real signal
    handler (`crash_signal_handler`/`install_crash_handler`, main.cpp) for
    `SIGSEGV`/`SIGABRT`/`SIGFPE`/`SIGILL`/`SIGBUS`, registered fresh on
    every `execv()`'d restart same as `SIGPIPE`'s `SIG_IGN` just above it.
    On a crash it writes a `backtrace_symbols_fd()` dump straight into
    `crash_log.txt` via a raw fd opened ahead of time in
    `install_crash_handler()` - no `std::ofstream`/`std::string` work
    inside the handler itself, since the heap or libc's own locks could be
    in a corrupted state exactly when this fires (see `man 7
    signal-safety`). `backtrace()` is warmed up once at startup so its
    first real (lazy-allocating) call isn't the one happening mid-signal.
    After writing the backtrace it restores the signal's default
    disposition and re-raises, so `main()`'s supervisor still sees a real
    `WIFSIGNALED()`/`WTERMSIG()` termination and its own crash-loop
    logging/give-up behavior is unchanged. `source/CMakeLists.txt` also
    now adds `-g` (debug info, zero runtime cost) and `-rdynamic` (so
    `backtrace_symbols_fd()` can resolve olli's own function names, not
    just bare addresses) to the non-MSVC build. Tested with the existing
    `--debug-crash` hook run inside a real tmux pty (the sandbox's fake
    `$TERM` masks it, same gotcha noted in the 2026-08-23 entry above):
    all 3 crash-loop attempts produced a correct backtrace pointing at
    `main_process()`, and the give-up-after-3 behavior was unaffected.
    Installed to `~/olli` via `install_to_home.sh`; the already-running
    `ron`/`claude` sessions won't have this until their next restart
    (crash or manual) picks up the new binary. Function names in the
    trace are still C++-mangled (e.g. `_Z12main_process...`) - pipe a
    line through `c++filt` to read it; not demangled in the handler
    itself since `abi::__cxa_demangle()` allocates, which is exactly what
    the handler otherwise avoids. Root cause of the `SIGABRT`s themselves
    is still not diagnosed - this only means the *next* one leaves real
    evidence instead of just a signal name.
  - **Root cause found and fixed 2026-09-22, for a separate `SIGSEGV`
    (not the `SIGABRT`s above) - `TOOL_WORKER_CLASS`'s own
    `INTERUPTED`/`PROCESSING` rendezvous had a real gap.** The new
    backtrace handler (above) caught two identical real crashes, 4 days
    apart, both inside an `nlohmann::json` copy constructor reached from
    `TOOL_WORKER_CLASS::thread_main()`'s own `registered_tool_defs =
    manual_tool_defs;` (`tool_worker.cpp`) - a classic torn read: one
    thread mutating the same `json`/`std::map`/`std::vector` storage
    while another copy-constructed from it. A second, independent agent
    (no access to the first one's hypothesis) investigated the same two
    backtraces from scratch and reached the identical root cause, which
    is what gave real confidence before touching anything.
    - **Why the original rendezvous (see the tool_worker + internal
      tools restoration entry, 2026-09-14/15 above) wasn't actually
      enough**: it only ever excluded `thread_main()` from *one* caller
      at a time - `PROCESSING` is exclusively set by `thread_main()`
      itself, never by a caller, and `INTERUPTED` is a single shared
      flag any finishing caller clears unconditionally, with no
      awareness of whether a *different* caller thread is still
      mid-access. Traced as genuinely reachable, not theoretical: the
      main loop's own tick, a task-runner script's own spawned
      `chat_thread` (`tools.cpp`), and `TOOL_DELEGATOR`'s own spawned
      `chat_thread` all call `tool_worker`'s accessors independently -
      two of those overlapping is what actually crashed it live.
    - **Fix: `state_mutex` (a real `std::mutex`), replacing the
      `INTERUPTED`/`PROCESSING` atomics pair entirely** - every accessor
      (`put_pending_call()`, `get_pending_result()`,
      `get_pending_event()`, `get_registered_tool_defs()`,
      `add_manual_tool_def()`, `set_identity()`) and `thread_main()`'s
      own tick now just take `state_mutex` for as long as they touch
      shared state, instead of doing the busy-wait dance. A deliberate,
      explicitly-discussed exception to "no program-wide mutexes" (the
      original constraint for this whole rewrite, see the 2026-09-14/15
      entry) - raised openly rather than slipped past it: the
      alternative (a lock-free atomic-swap/RCU-style publish for the
      `json` snapshot, a real lock-free MPMC queue for the FIFOs) avoids
      blocking entirely but is meaningfully more new, hand-rolled
      complexity in exactly the area that just produced a subtle
      concurrency bug, for critical sections that are short and
      low-contention (not a hot path) - blocking costs nothing
      measurable here, and a mutex is far easier to verify correct by
      inspection. User's own call, made with that tradeoff in front of
      them.
    - Verified live: clean build under `-Wall -Wextra -Wconversion`
      etc., a real interactive session with tool registration/dispatch/
      streaming all confirmed working, including deliberately exercising
      the exact concurrent-access shape that used to race (a
      task-runner script's own instance running while the main chat and
      sidetrack's second-guess pass are also active) - no deadlock, no
      hang, no crash.
    - **Not yet deployed to `~/olli`** as of this entry - confirm
      `install_to_home.sh` has actually been run before assuming a live
      session has this fix.
    - **Separate, pre-existing bug found incidentally while testing
      shutdown - root-caused and fixed 2026-09-22.** A clean `bye`/`quit`
      exit could abort, confirmed reproducing on the *old*, pre-mutex
      binary too, so unrelated to the mutex fix above - just surfaced by
      the same testing pass. Two independent sources of the identical
      `std::terminate`/`SIGABRT` crash (same backtrace signature both
      times), both the same structural gap: `ollama_system::
      request_exit()` (`olla.cpp`) already does exactly the right thing
      - interrupt any in-flight response, then join `chat_thread` - but
      it was only ever called on the *main* `chat` object
      (`main.cpp`). Two other things own their own `ollama_system`
      (and thus their own `chat_thread`) and got no such treatment:
      1. **`chat.background_tasks`** - each task-runner automation or
         `consult_expert` delegation is its own instance. Normally
         `process()`'s PART 2 joins a finished one's thread each tick,
         but once `bye` sets `running = false`, the main loop never
         calls `chat.process()` again, so that cleanup simply stops
         running. Anything still mid-response at that exact moment sat
         there, still joinable, until `chat` itself was destroyed at the
         end of `main_process()`.
      2. **`sidetrack`'s own `SIDETRACK_CHAT_INSTANCE`** (`sidetrack.h`)
         - same shape: its own `chat_thread`, spawned per second-guess/
         consolidate cycle, never explicitly joined at shutdown
         (`sidetrack.thread_stop()` was commented out in `main.cpp` - a
         stale leftover from when sidetrack had a dedicated thread of
         its own, which it hasn't since the 2026-08-29 rewrite; removed
         as dead code in this same change). If a review pass happened to
         still be streaming when `bye` landed - which can happen at
         essentially any moment, since second-guess runs automatically,
         unprompted, after nearly every turn - same crash.
      - **Fix**: two small new public methods, each just looping the
        already-correct `request_exit()` over what they own -
        `ollama_system::shutdown_background_tasks()` (`olla.h`/`.cpp`)
        and `SIDETRACK_CLASS::shutdown()` (`sidetrack.h`/`.cpp`). Both
        called from `main.cpp`'s shutdown sequence, *before*
        `io_worker.thread_stop()`/`tool_worker.thread_stop()` - so
        anything still mid-flight gets torn down while its dependencies
        are still alive, not after. No new state, no new locking -
        `request_exit()`'s own existing logic (already used correctly
        for the main `chat` instance) is just reused per-instance.
      - **Verified live**: ~9 rapid "chat, then immediately `bye`"
        attempts across several fresh sessions, deliberately timed to
        land while a sidetrack review pass was confirmed actively
        streaming (polled `debug_full_history.txt` for "review started"
        before sending `bye`) - every attempt exited cleanly (`chat /
        EVENT: instance closed`, no new `crash_log.txt` entry), where
        the identical timing reliably crashed before this fix.
- **Found and fixed 2026-09-22: `tool_worker`'s shared result/event queue
  had no correlation to which conversation was actually waiting - three
  independent live bugs, all one root cause.** Found via a 90-minute
  exploratory testing round (following the pattern from the 2026-09-16/17
  rounds): `cancel_timer` silently producing no result under rapid-fire
  input, a task-runner's "turn off all the lights" line firing its action
  but narrating it as the answer to a later, unrelated `[ASK]` prompt, and
  a task-runner's own timer event leaking into the main chat after the
  script that set it had already closed - three different-looking
  symptoms, traced back to one thing: `TOOL_WORKER_CLASS`'s
  `pending_results`/`pending_events` (`tool_worker.h`) are a single shared
  queue, and every `ollama_system` instance that shares this one worker
  (main chat, a task-runner's own instance, a delegate's own instance)
  used to just claim whichever result was oldest, with nothing recording
  which instance actually dispatched which call.
  - **Phase 1 - results, fixed and shipped**: `TOOL_RESULT` already
    carried `call_id` (`remote_tools.h`) - the data needed for correct
    correlation already existed, it just wasn't used. Fix: `ollama_system`
    gained `outstanding_tool_call_ids` (`olla.h`) - ids this instance has
    dispatched but not yet claimed a result for, pushed in
    `dispatch_tool_call()` (`tools.cpp`) right before `put_pending_call()`.
    `TOOL_WORKER_CLASS::get_pending_result()` gained an id-aware overload
    (`tool_worker.h`/`.cpp`) that claims one specific call's result
    instead of blindly popping the front; `process()`'s own PART 5
    (`olla.cpp`) and the task-runner's own `DELAY_TOOL_RETURNS` pre-drain
    loop (`tools.cpp`, `TOOL_TASK_RUNNER::handle_tool()`) both switched to
    it, so an instance only ever claims its own. No global state, no new
    mutex - `outstanding_tool_call_ids` is a plain per-instance member;
    the existing `state_mutex` (2026-09-22 entry above) already covers
    the new id-aware accessor the same way it covers every other one.
    - **Leak found by review, fixed same day**: claiming-by-id meant a
      result nobody ever asks for again just sits in `pending_results`
      forever - and a background task/delegate instance can finish (its
      own script doesn't wait for every call it fired) while one of its
      calls is still outstanding, about to be destroyed with nobody left
      to claim its eventual result. Fixed with
      `TOOL_WORKER_CLASS::abandon_call(call_id)` - marks an id so
      `thread_main()`'s existing per-tick pass drops a matching result
      instead of keeping it, called right before `background_tasks.erase()`
      (`olla.cpp` PART 2) for every id still outstanding on the instance
      about to be destroyed. Bounded: every dispatched call already gets a
      `call_deadlines` entry and is guaranteed *some* eventual
      `pending_results` entry (a real answer or the existing
      `CALL_TIMEOUT_SECONDS` timeout's own synthesized one), so an
      abandoned id can't wait longer than that before being cleaned up.
    - Two independent code-review passes (fresh subagents, no access to
      each other's findings) confirmed: no globals, no new mutexes beyond
      the one sanctioned exception, no signature changes to `process()`/
      `dispatch_tool_call()`/`thread_main()` - only new methods/members
      added, exactly the "functions only call variables passed through
      their own signatures" scope this was built to.
    - **Verified live**: re-ran the exact `cancel_timer`/rapid-fire-input
      repro and `system_test.task`'s "turn off all the lights" line
      end-to-end against the fixed binary - both confirmed correct every
      time, no more stray content masquerading as a different call's
      answer.
  - **Phase 2 - events, data plumbing shipped, behavior change disabled
    pending further investigation.** An event (a timer expiring) has no
    `call_id` at all, unlike a result - nothing asked for it. Design
    (agreed with the user before building): reuse the *originating* call's
    id as the event's own "birth certificate" when one exists (a timer
    remembers the `call_id` of the `set_timer` call that created it,
    stamps it on the eventual expiry event); a reserved sentinel id,
    `EVENT_NO_ORIGIN_ID = "no_origin_call"`
    (`tools/olli_link/olli_link.hpp`, mirrored independently in
    `source/remote_tools.h` - the two builds don't share headers, see
    `tools/PROTOCOL.md`'s "Repo / build layout") for an event with no
    originating call at all (ambient - `presence`). One uniform lookup
    either way, no missing-field special case.
    - Wire protocol: `event` messages gained `origin_id`
      (`tools/PROTOCOL.md`). `OLLI_LINK::send_event()` gained a defaulted
      third parameter, so `presence.cpp`'s existing call site needed zero
      changes - the default *is* the correct value for it.
      `tools/clock/clock.cpp`'s `ActiveTimer` gained `origin_call_id`, set
      from `set_timer`'s own `call_id`, stamped onto the expiry event.
    - `ollama_system` gained `owned_tool_call_ids` (`olla.h`) - every call
      id an instance has *ever* dispatched, for its whole life, unlike
      `outstanding_tool_call_ids` above (never pruned - a remote tool's
      standing state can outlive the immediate call by a long time, same
      "never pruned" tradeoff `active_timers` itself already accepts,
      `clock.cpp`).
    - All of the above is fully wired, code-reviewed, and confirmed
      correct - `EVENT_NO_ORIGIN_ID` verified to match byte-for-byte
      between its two independent copies, `origin_call_id` confirmed
      always populated, both draining sites confirmed to check the
      correct instance's own list.
    - **What's NOT enabled**: actually *using* `owned_tool_call_ids` to
      change how an unowned event gets narrated (`process()`'s PART 5,
      `olla.cpp`; the task-runner's own end-of-script replay,
      `tools.cpp`). A "this wasn't triggered by anything you asked"
      `Special_Instruction` reliably provoked the model into issuing a
      follow-up tool call instead of replying in plain text, far more
      often than the default framing ever did - and that collided, live,
      reproduced 3 of 4 attempts, with a **pre-existing** race: a timer's
      `on_expire_tool` action dispatches through the separate
      `pending_tool_calls` queue (`handle_instance_tools()`, `tools.cpp`),
      while the model's own reactive tool call goes through
      `last_received.tool_calls` - and `pending_tool_calls`' own comment
      in `olla.h` already documented the underlying gap ("`last_received`
      gets reset at the top of every `send()` call, so anything sitting
      in it could be silently dropped if a new turn started first").
      Worse than a dropped call: `integrate_tool_result()`'s own call to
      `send()` is fully synchronous, blocking whichever thread is running
      `process()` on the HTTP round-trip to Ollama - when this went wrong
      live, the *entire program* stopped ticking for minutes, not just
      one narration. Root cause not confirmed - no `ptrace`/`gdb` access
      in the sandbox this was investigated in, only `/proc`-level thread
      state (consistently `futex_do_wait`, not conclusive on its own).
      Reverted to the plain default framing (identical to what's run all
      session without incident) rather than ship something that can
      freeze the whole program. Whoever picks this back up: the `is_own`
      lookup itself (`std::find` against `owned_tool_call_ids`) is
      trivial and already proven correct - the fix needed is on the
      `pending_tool_calls`/`last_received` race and/or making
      `integrate_tool_result()`'s `send()` non-blocking, not in the
      origin_id plumbing itself. A real debugger (not blocked by sandbox
      `ptrace` restrictions) would likely resolve this quickly.
  - **Also fixed same session, unrelated root cause**: `set_hue_light`'s
    own result string embedded the Hue bridge's raw native 0-254
    brightness value verbatim (`tools/hue/hue.cpp`) - the *input*-side
    percent-to-raw conversion was already fixed (an earlier session), but
    nothing converted the *output* back, so a model told to report a
    result "without changing the facts" read a requested 30% back as
    "76%". Fixed by rewriting every `/bri` leaf in the bridge's own
    success-response JSON, in place, using the same
    `bri_to_brightness_percent()` `list_hue_lights` already had. Verified
    live: requested 30% -> bridge reports 30 -> narrated correctly.
- **Found and fixed 2026-09-23: `sidetrack-second-guess` could silently
  override a decision the user had already explicitly made, with a real
  physical side effect and zero trace on screen.** Found via a 90-minute
  exploratory testing round: given a conversation ending on the user's own
  contradictory-but-final decision ("leave the lights as they are"), the
  main chat correctly did nothing - but the second-guess review pass
  (`SIDETRACK_CLASS::run_second_guess()`, `sidetrack.cpp`) then
  autonomously called `set_hue_light(on:false)` on its own judgment,
  physically turning off all the lights, and the code only ever committed
  the model's own *spoken text* to history - when the text came back
  empty (which it did here), the whole thing was logged as "empty answer -
  nothing committed" with no indication anywhere a real user would see
  that a real action had just fired.
  - **Root cause is architectural, not a typo**: `SIDETRACK_CHAT_INSTANCE`
    is deliberately handed the REAL `tool_worker` and the REAL main chat's
    own `comms` (unlike consolidation's own throwaway instance, which gets
    neither) - a tool call it decides to make has genuine real-world
    effects, same as anything the main chat itself dispatches. That's
    intentional (see the design discussion below), not itself the bug.
  - **The actual purpose, per the user**: second-guess exists to combine
    the *speed* of a non-thinking fast reply with the *quality* of a
    thinking one, without paying thinking mode's latency on every turn -
    reply fast, then reconsider in the background and correct if wrong
    ("the answer is blue... wait, green is better"), including actually
    following through on something the fast reply claimed to do but
    didn't. This is a recognized pattern in LLM-agent literature (similar
    to published "Self-Refine"/"Reflexion" techniques) - the user arrived
    at it independently. The *implementation* had drifted wider than that
    scope, though: its actual prompt ("more needed to be done or said?")
    invited it to independently decide *new* things should happen, not
    just correct/complete what it already said - which is what let it
    reach past correcting its own answer into overriding the user's own
    separate decision.
  - **Fix, two parts, agreed with the user before building**:
    1. **Narrower prompts** (three strings in `run_second_guess()`,
       stages 2 and 4) - rescoped to "was your reply accurate, did you
       follow through on anything you claimed - correct it if not, but
       never introduce a new action, and never override a decision the
       user already explicitly made." A wording mitigation, not a hard
       guarantee (still relies on the model following it) - live-tested,
       the exact repro no longer reproduces, though the model still
       occasionally re-issues a redundant (harmless in that case) call;
       what changed is it now explains the inconsistency in the visible
       chat instead of staying silent about it.
    2. **Structural fix for the silence itself**: new
       `SIDETRACK_CLASS::second_guess_actions_taken` (`sidetrack.h`) -
       captures the names of any tool calls actually dispatched, at the
       one tick `last_received.tool_calls` is still populated before
       `handle_instance_tools()` clears it to dispatch (by the time the
       review reaches its own "commit to history" step, that list is
       already empty - the old code had nothing left to report by then).
       Whenever a review pass ends with real action taken but no spoken
       text, a plain fallback note ("(Took action on review:
       set_hue_light.)") now gets committed to the real, visible
       conversation instead of nothing - across all 3 places the pass can
       end. **First review pass on this found a real double-counting
       bug**: the capture condition was missing an `!is_processing` check,
       so it could re-append the same call name across multiple polling
       ticks before the real dispatch actually cleared `tool_calls`
       (`last_received.complete` flips true slightly before
       `is_processing` flips false, inside `send()`, `olla.cpp`) - fixed
       by adding that check to both capture sites, re-reviewed clean.
  - **Second, separate bug found live while re-testing the first fix**:
    `SIDETRACK_CLASS::check()` calls `run_consolidation()` then
    `run_second_guess()` every tick, unconditionally, with zero
    coordination between them - both operate on the exact same shared
    `SIDETRACK_CHAT_INSTANCE` (`history`/`PROPS`/`debug_label`/its own
    `chat_thread`). Second-guess's own review call is asynchronous (spawns
    a real background thread, `run_second_guess()` just polls across many
    ticks while it's in flight); nothing stopped consolidation's own
    synchronous pass (which clears/reconfigures that same instance) from
    *starting* while second-guess's background thread was still actively
    running - confirmed live: a second-guess follow-up call ended up
    dispatched under consolidation's clobbered state/label, firing yet
    another real `set_hue_light` call against already-corrupted context.
    - **Fix**: `run_consolidation()`'s own stage-1-to-2 transition now
      also requires `second_guess_stage == 100` (second-guess's fully-idle
      resting state), not just its own idle timer being ready. The user's
      own idea, chosen over an earlier draft gated on
      `SIDETRACK_CHAT_INSTANCE.is_processing` instead - `is_processing`
      alone leaves a real gap (the moment between second-guess's own two
      calls, where it reads false but the review cycle isn't actually
      done), which `second_guess_stage == 100` closes completely, since it
      only reaches 100 once the *whole* cycle - including any follow-up
      call and its own commit-to-history step - is finished.
      `run_clear_context()` was checked and confirmed to only ever touch
      `main_instance` (the real chat), never `SIDETRACK_CHAT_INSTANCE` -
      not part of this risk at all.
    - **No new mutex** - both routines' own stage variables are only ever
      touched by the single main thread (confirmed by tracing every
      access site); the only actual background thread involved
      (`start_second_guess_call()`'s own spawned `chat_thread`) never
      touches `second_guess_stage` at all. Independently re-verified:
      `run_consolidation()`'s own stage-2 body is one straight-line
      synchronous call with no yield points, so by the time
      `run_second_guess()` even runs on a given tick, consolidation has
      either already fully finished or hasn't started - no partial-
      completion window exists to hit.
  - Both fixes independently code-reviewed (two separate passes, fresh
    agents) and live-tested against the original repro plus a normal
    idle-timer consolidation pass, confirming no regression.
- **Found and fixed 2026-09-23: nothing stopped two copies of the same
  remote tool, or two concurrent `olli` processes, from silently stepping
  on each other.** Same 90-minute testing round: a remote-tool listener
  bind failure left `clock`/`hue` retrying forever with zero error
  anywhere - traced to the user's own concurrent `ron` profile session
  already holding the fixed, hardcoded remote-tool port
  (`REMOTE_TOOL_LISTENER::PORT = 47601`, `remote_tools.h`) - every olli
  process on a machine shares this one port, with no per-profile
  distinction at all.
  - **Two separate problems, two separate fixes, both the user's own
    proposed shape**:
    1. **Two instances of the *same* remote tool** (e.g. two `./clock`
       processes) - fixed with a non-blocking `flock()`-based single-
       instance lock in the shared `tools/olli_link/` plumbing every
       remote tool links against, keyed off the tool's own first
       registered function name (already passed into `OLLI_LINK`'s
       constructor via `register_message` - no new parameter, no changes
       needed to any individual tool's own `.cpp`/`Makefile` at all,
       confirmed by rebuilding all 4 tools - `clock`/`hue`/`presence`/
       `rag_tool` - with zero edits on their end). A duplicate instance
       keeps running (its own local display still works) but `service()`
       never calls `try_connect()` for it - `sock_fd` stays -1 forever.
       The OS releases the lock automatically on exit however the process
       ends (clean, crash, `kill -9`), so there's no stale-lock case to
       handle. Live-tested: started two `./clock` processes against a
       live olli - only the first opened a real socket and served a real
       `get_clock_time` request end-to-end; the second had no socket at
       all and reported "Another instance of this tool is already
       running - not connecting." once, not spammed every tick.
    2. **Two concurrent `olli` processes** (different profiles, or the
       same one twice) - the user's own call: don't try to prevent this
       or add per-profile ports (a bigger redesign), just make the
       *already-graceful* degradation loud instead of silent.
       `REMOTE_TOOL_LISTENER::bind_failed()` (`remote_tools.h`) exposes
       what was already tracked internally; `TOOL_WORKER_CLASS::
       thread_main()` (`tool_worker.cpp`) logs one clear event right after
       construction if it's true. Still not fatal - the losing instance
       just runs on built-in tools alone for its whole session, exactly
       as before - but now says so once, instead of a user only ever
       seeing "Not connected to olli - retrying..." forever on the tool's
       own display with no explanation why. Live-tested: two concurrent
       `olli` processes (different profiles) - the second logged the
       notice once and kept working correctly on built-in tools only
       (confirmed with a real non-tool question).
  - Both independently code-reviewed; the lock fix flagged one cosmetic,
    non-blocking note (treats any non-EWOULDBLOCK `flock()` failure the
    same as "genuine twin," not distinguishing a rare unrelated system
    error) - not acted on, not considered worth the complexity.
- **Found and fixed 2026-09-04: `qwen3:8b` silently refusing to call
  `run_automation_task` for an unfamiliar task name.** After adding a new
  `.task` file (`print test`) to a profile's `scripts/` directory, saying
  "run print test" produced a generic in-persona non-answer instead of the
  automation running - looked at first like a matching bug in
  `TOOL_TASK_RUNNER::handle_tool()`, but `debug_full_history.txt` showed
  the model never even emitted a `[tool_calls: run_automation_task(...)]`
  entry for that phrase, while the exact same session's "run system test"
  produced one immediately. Root cause: `register_tool()`'s schema
  described the tool as being for "a home automation macro" and named
  only the two original task phrases as examples - a task named "print
  test" doesn't sound like home automation, so the model decided up front
  not to try the tool at all, rather than attempting it and getting it
  wrong. Fixed alongside the `TASK_PHRASE`→`TASK_NAME` rename above -
  see that entry (under "Display / OUTPUT_CLASS") for the actual code
  change. Separately, also noticed the model's own canned confused
  response ("you lost the signal, ghost. try again. what do you want?")
  had accumulated 6 verbatim repeats in one profile's `history.json`
  across sessions, and appeared to be reinforcing itself (the model
  reproducing its own past non-answer rather than reasoning fresh) - fixed
  by having `main.cpp` delete the profile's `history.json` at every
  startup (`std::filesystem::remove`, right next to the existing
  `DEBUG_LOG_CLASS::instance().reset()` call for `debug_full_history.txt`,
  same "wipe fresh every launch" reasoning). Deliberate tradeoff, not a
  bug: this profile no longer remembers anything across a restart at all
  - acceptable per the user's own call, since a long-running session still
  gets independent persistence through sidetrack's consolidation path.

## Display / OUTPUT_CLASS

- **Done 2026-09-03: per-instance chat colors, driven by COMMS instead of
  hardcoded in the display function.** `comms.h` gained two `int` fields,
  `INPUT_FROM_LLM_COLOR`/`INPUT_FROM_USER_COLOR` - the ncurses attribute
  value (`COLOR_PAIR(n) | A_DIM`-shaped) each buffer should render with,
  same type `NCURSES_TEXT_PANEL::append()`'s own `attr` parameter already
  takes (user_io.h). Defaults match what was already on screen (grey user
  input via `COLOR_PAIR(1) | A_DIM`, `0`/plain for LLM output) - pulling in
  `<ncursesw/curses.h>` for the macros was a deliberate, flagged tradeoff:
  `comms.h` is included very widely and was previously ncurses-free by
  design, and `PAIR_USER_INPUT_GREY`'s own pair index (1) is now duplicated
  between `comms.h` and `user_io.cpp` rather than shared from one place -
  kept simple on purpose, not revisited.
  - `IO_WORKER_CLASS::exchange()` (io_worker.cpp) copies both fields from
    the real `comms` into its own `comms_buffer` each tick, alongside the
    existing text-buffer relay - plain assignment, not append-then-clear,
    since a color is a current setting, not accumulating content.
  - `display_with_ncurses()` (user_io.cpp) reads `comms.INPUT_FROM_USER_
    COLOR`/`INPUT_FROM_LLM_COLOR` at its two render call sites now, instead
    of a local `user_attr` variable and a bare `0`. `PAIR_USER_INPUT_GREY`
    itself still only exists to `init_pair()` index 1 at ncurses startup -
    nothing renders with it directly anymore.
  - **Distinct colors given to background instances**, so their output
    reads as visually separate from the main chat's white/grey: task-runner
    automations (`TOOL_TASK_RUNNER::handle_tool()`) get bright cyan/yellow
    (pair indices 2/3); delegator sub-agents (`TOOL_DELEGATOR::handle_tool()`)
    get bright magenta/green (pair indices 4/5). Both set on the spawned
    instance's own `instance_comms` right after `spawn_background_task()`,
    same duplicated-index tradeoff as pair 1 above - `user_io.cpp` defines
    and `init_pair()`s all of them, `tools.cpp` references the raw index
    numbers directly (both files already reachable via the same include
    chain, no new dependency).
  - **Delegator's `stream_output` flipped back to `true`** (had been set
    `false` earlier the same session specifically to stop a sub-agent's
    answer from appearing twice - see the TOOL_DELEGATOR entry above).
    With distinct colors now in place, the double appearance actually reads
    as intentional: the live magenta/green stream shows the specialist
    working, the final white/grey narration is the polished answer -
    rather than looking like an accidental repeat, which is what it looked
    like when both were the same color.

- **Done 2026-08-27: right-side tools panel.** `display_with_ncurses()`
  (user_io.cpp) now reserves a fixed-width column on the right (`win_tools`,
  full screen height, hidden below ~43 total columns rather than squeezing
  everything else unreadably thin) listing every currently available tool
  name. `IO_WORKER_CLASS::exchange()` (io_worker.cpp) takes the caller's
  `tools_list` now and copies just the names into its own `tool_names`
  member at the same PROCESSING-wait sync point it already uses for
  `staged` - reuses each tool's own `register_tool()` into a throwaway json
  array rather than adding a separate name-only accessor to `TOOL_BASE`, so
  there's one source of truth for what counts as "available."
- **Done 2026-09-02: task runner (`TOOL_TASK_RUNNER::handle_tool`,
  tools.cpp) display bug, root cause fully resolved.** Originally: running
  `run system test` (2026-08-21) surfaced raw keystrokes (including a
  literal `\r\n` on Enter) echoing straight to the terminal every tick
  while ncurses owned the screen (the local `KEYBOARD_INPUT`'s
  `PROPS.RAW_ECHO` never set to `false`), plus the function's own
  `cout <<` debug prints bypassing the buffer-pull pattern entirely. Both
  are gone now - the whole function was rewritten to a state-machine loop
  driving `comms`/`io_worker.exchange()` like everything else, with no
  local `KEYBOARD_INPUT` or raw `cout` left at all. See the task-runner
  rewrite entry under "Session & model behavior" for full detail.
- **Done 2026-09-04: task runner scripting overhaul - disk-loaded `.task`
  files, `[PAUSE]`/`[ASK]`/`[PRINT]`, dynamic tool description.**
  `TASK_SIMPLE_MANAGER::load_all_task()` (`tools_helper.cpp`) no longer
  hardcodes tasks in C++ - it reads every `*.task` file directly under a
  `scripts_dir` path instead, parsing `NAME:`/`PURPOSE:`/`DIRECTORY:`
  header lines up to a literal `---` separator, then treating every
  remaining non-empty line as one `COMMANDS` entry, verbatim (including
  any `[...]` marker prefix). `TASK_SIMPLE::TASK_PHRASE` renamed to
  `TASK_NAME` throughout (`tools_helper.h`/`.cpp`, `tools.cpp`) to match:
  the file's `NAME:` field is meant to hold the task's bare name with no
  leading verb ("system test", not "run system test") - the earlier
  phrase-based matching required the model to also guess whether to keep
  or drop the verb, which turned out to be a real source of match
  failures (see "Session & model behavior" below).
  - **Loading moved out of the constructor.** `TASK_SIMPLE_MANAGER` used
    to load its (then-hardcoded) list from its own constructor. That
    doesn't work for a real directory path: `TOOL_TASK_RUNNER` (which
    owns a `task_manager` member) gets constructed in
    `populate_default_tools()` (`olla.cpp`), called from `main.cpp`
    *before* `main.cpp` ever sets `chat.PROPS.OLLI_DIRECTORY` - a
    constructor has nothing to read from yet. Fixed by dropping the
    constructor entirely, giving `load_all_task()` a `scripts_dir`
    parameter, and calling it from `TOOL_TASK_RUNNER::configure()`
    (`tools.cpp`) right after `OLLI_DIRECTORY` is set - `configure()` is
    already the existing per-tool hook that runs once `OLLI_DIRECTORY` is
    known (`ollama_system::open()`), so no changes to `main.cpp`'s call
    ordering were needed. Any other tool needing something set up between
    construction and `chat.open()` has the same trap - hook into
    `configure()`, don't rely on a constructor.
  - **Hot reload.** `handle_tool()` also calls `task_manager.load_all_task()`
    fresh at the top of every `run_automation_task` call (not just once at
    startup), and `register_tool()` reloads it too before building the
    tool's JSON schema - an edited/added/removed `.task` file takes effect
    on the very next request, no olli restart needed, whether or not that
    request even mentions automation.
  - **`SCRIPT_STATE`'s switch pulled out of `handle_tool()`** into a free
    function `advance_script_state()` (anonymous namespace, `tools.cpp`),
    taking only `state`/`i`/`current_input`/`found_task`/`instance`/
    `instance_comms`/`tools_list` by reference. Deliberately a free
    function, not a `TOOL_TASK_RUNNER` member - it structurally can't
    reach `chat`/`comms`/`tc_id`/`io_worker`/`task_manager`/
    `OLLI_DIRECTORY` even by accident, so the switch can keep growing new
    command types without `handle_tool()` itself bloating or picking up
    coupling it doesn't need. `SCRIPT_STATE` itself moved to the same
    anonymous namespace (was previously declared inside `handle_tool()`)
    so it can appear in the function's signature.
  - **Markers renamed and one added.** `[[ENTER TO CONTINUE]]`/`[[ASK]]`
    (double-bracket, inconsistent single-word-vs-phrase style) became
    `[PAUSE]`/`[ASK]` (single-bracket, both single keywords). New:
    `[PRINT]<text>` - displays `<text>` verbatim (no separator bar, no
    label, so many `[PRINT]` lines in a row read cleanly with nothing
    between them) and immediately advances to the next command - no LLM
    call, no waiting. Structurally different from `[PAUSE]`/`[ASK]`: those
    hand off to a `WAIT_*` state that increments `i` once the wait
    resolves, but `[PRINT]` has nothing to wait for, so it increments `i`
    itself right inside the `GET_COMMAND` branch instead.
  - **Two display bugs fixed along the way.** `[ASK]`'s `REQUEST:` line
    used to include the literal `"[ASK]"` marker text in what got shown
    on screen (`"REQUEST: " + command`, with `command` still carrying the
    unstripped prefix) - fixed with `command.substr(5)`. Separately, the
    `"INPUT: ..."` display line moved from `GET_COMMAND`'s plain-command
    branch to `EXECUTE_COMMAND` (built from `current_input`, not
    `command`) - it now uniformly shows whatever's actually about to be
    sent to the LLM, whether that's a plain script line or a typed
    `[ASK]` answer, where previously a typed `[ASK]` answer was sent with
    no display at all.
  - **`register_tool()`'s schema stopped hardcoding examples.** It used
    to describe `run_automation_task` as being for "a home automation
    macro" and list the two original task names as its only examples -
    directly caused the model to refuse even attempting the tool for a
    new task whose name didn't resemble either example or "home
    automation" (confirmed via `debug_full_history.txt`: no
    `[tool_calls: run_automation_task(...)]` entry at all for the
    refused attempts, vs. a clean one for a phrase matching an example).
    Description is now generic and explicitly tells the model to attempt
    the call even on an uncertain guess, since a miss is safe; separately,
    `intent_phrase`'s own parameter description is now built at
    `register_tool()` time from the live `task_manager.TASK_LIST`, so the
    model sees the real current task names without those names being
    hardcoded anywhere - deliberately *not* done by dumping the full list
    into the always-present top-level tool description too, since that
    cost would scale with however many tasks exist regardless of
    relevance; instead `handle_tool()`'s "no automation found" error
    result also echoes the same live list, so that cost only applies on
    an actual miss.
  - Sample `.task` files (`system test`, `process resume`, `print test`,
    plus an original creative one, `fitter status`) now live under
    `sample_scripts/` in the repo - copy into a profile's own `scripts/`
    directory to use them; `load_all_task()` only ever reads from a
    profile's `scripts/`, never from `sample_scripts/` directly.
- **Filter tool calls and other non-conversational text out of the chat
  log** - `OUTPUT_CLASS::append_to_chat_log()` (user_io.cpp) just logs
  whatever flows through `chat_response`, same as the screen shows. Seen
  in testing: a malformed tool call streamed as plain content instead of
  landing in the structured `tool_calls` field (`response_buffer += c;`,
  olla.cpp ~line 1317, vs. the proper `tool_calls` handling right below
  it at ~line 1321) - showed up as a literal
  `<tools>{"name": "get_current_time", ...}</tools>` line in the log.
  The log should probably strip that kind of artifact even where the
  on-screen display doesn't bother.
- **Done (2026-08-26)**: keyboard input and screen drawing moved off the
  main thread onto their own `IO_WORKER_CLASS` (`io_worker.h`/`.cpp`) -
  see "What we built today: IO_WORKER_CLASS + COMMS" below.
  `AUDIO_CONTROL_CLASS`'s own coupling (it still owns both Voca and TTS,
  still polls `tts.isSpeaking()` to pause/resume Voca) was deliberately
  left as-is per the note this replaces - the worker just became the sole
  poller of `popVocaEvent()` instead of `main.cpp`, not a relocation of
  `voca`/`tts` themselves.

### What we built earlier: the buffer-pull pattern (superseded 2026-08-26)

**Update 2026-08-26**: the three loose members this section describes
(`response_buffer`/`thinking_buffer`/`log_buffer` directly on
`ollama_system`) got bundled into one `COMMS comms` member instead
(`comms.h`/`.cpp`, gained a fourth buffer `tts_buffer` and an `audio`
pointer along the way) - `OUTPUT_CLASS::get_response()` now takes
`COMMS&`, not `ollama_system&`. The *shape* described below (pull, not
push; producer never knows a consumer exists) is unchanged and still the
reason this works - see "What we built today: IO_WORKER_CLASS + COMMS"
below for what actually changed and why.

The problem this solved: `ollama_system::send()` streams a response on its
own background thread (`chat_thread`), but the code that displays things to
the user (`OUTPUT_CLASS`, living in `CLASS_SYSTEM`/`main.cpp`) has no
reliable way to reach into a `send()` call in progress - especially for
instances with no path back to `CLASS_SYSTEM` at all (sidetrack's
`SIDETRACK_CHAT_INSTANCE`, task-runner automation instances). Threading a
pointer/reference into `send()` itself (or further, into every place
`ollama_system` gets constructed) was the alternative, and would have meant
real coupling in a direction that doesn't exist today.

The shape that solved it instead, entirely on the *producer* side:

1. `ollama_system` grew three plain public `std::string` members -
   `response_buffer`, `thinking_buffer`, `log_buffer` (olla.h) - appended to
   right where the old direct `std::cout`/status-print calls used to be,
   guarded by one shared `output_buffer_mutex` (`inline std::mutex`, same
   `inline`-not-`static` reasoning as `history_mutex` - see the comment next
   to it in olla.h).
2. `ollama_system` never needs to know an `OUTPUT_CLASS` exists. It just
   fills its own buffers, blissfully unaware anything is reading them.
3. `OUTPUT_CLASS::get_response(ollama_system& chat)` (user_io.cpp) is the
   *consumer* side: it reaches in, locks `output_buffer_mutex`, copies each
   buffer's contents out and clears the source, every tick. It's a pull, not
   a push - the caller (`main.cpp`) decides *when* and *which* instances to
   pull from (`chat` itself, each of `chat.background_tasks` via
   `ollama_system::pull_background_output()`, sidetrack's
   `SIDETRACK_CHAT_INSTANCE` via `SIDETRACK_CLASS::pull_output()`).
4. `OUTPUT_CLASS::display()`/`display_with_ncurses()` then just prints
   whatever accumulated and clears it - same check-act-clear shape
   `ollama_system::write_to_tts()` already used for `tts_buffer`, which is
   really the same pattern one step earlier (also cross-thread, just never
   generalized past TTS before now).

The reason this beat a pointer/global: nothing upstream (`ollama_system`,
its tool handlers, its background instances) needs to change when a new
consumer wants to look at its output, and a consumer can choose per-tick
whether a given instance's output should even be visible (e.g. main.cpp
currently pulls sidetrack and background tasks but nothing pulls the
delegator's `sub_agent`, which can't be reached this way at all - it's a
local variable, synchronous, gone before any tick could reach it).

### What we built today (2026-08-26): IO_WORKER_CLASS + COMMS

The problem this solved: keyboard reading, voice-event polling, and screen
drawing all lived inline in `main.cpp`'s own loop, interleaved with
chat/model logic (`chat.process()`, `sidetrack.check()`) on the same
thread. `KEYBOARD_INPUT`/`OUTPUT_CLASS` (`user_io.h`/`.cpp`) turned out to
have zero built-in thread-safety of their own once we looked closely - raw
termios manipulation on `STDIN_FILENO`, unlocked plain fields, and ncurses
itself is single-thread-only - so moving them off the main thread meant
picking one thread as their sole, permanent owner rather than sharing
access.

1. **`COMMS` (`comms.h`/`.cpp`)** - bundled `ollama_system`'s four output
   buffers (see the superseded section above) plus a new `audio` pointer
   (replacing a process-wide `g_audio_control` global - each instance's
   `COMMS` points at whichever `AUDIO_CONTROL_CLASS` it should speak
   through, so a future different `COMMS`, e.g. a remote session, doesn't
   have to share the one local speaker) and three input-direction signals:
   `send`/`submitted_line` (a line ready to submit), `stop_requested`
   (abort in-flight generation/speech), `exit_requested` (Ctrl+C).
2. **`IO_WORKER_CLASS` (`io_worker.h`/`.cpp`)** - owns `KEYBOARD_INPUT`/
   `OUTPUT_CLASS` directly as members (moved off `CLASS_SYSTEM`, which no
   longer has them), runs its own background thread. Grew out of a
   generic `WORKER_THREAD_CLASS` skeleton (`templates/worker_thread.h`/
   `.cpp` - copy-and-rename template, not meant to be included directly)
   built earlier the same day as a reusable background-thread-plus-
   main-thread-check-in shape modeled on `SIDETRACK_CLASS`'s own two-
   thread design.
   - `thread_main()` (its own thread): reads the keyboard, polls/merges
     voice events, interrupts `sidetrack`/`audio` directly (it already
     holds references to both), drains `chat`/background-tasks/
     sidetrack's comms into the screen, draws. Stages anything the main
     thread needs to know (a submission, an interrupt, an exit request)
     into a locally-held `COMMS` first.
   - `exchange(COMMS& comms)` (called once per `main.cpp`'s own tick,
     passed `chat.comms`): the *only* thing that crosses the thread
     boundary is `comms` - relays whatever got staged, under a small
     two-flag lock (`INTERUPTED`/`PROCESSING`, adapted from
     `WORKER_THREAD_CLASS`) so a submission never gets read half-written.
   - `main.cpp`'s loop shrank accordingly - `chat.input()`/`jump_input()`
     (olla.cpp) now read `comms.send`/`stop_requested` instead of
     `key_input` directly, since they can't reach `IO_WORKER_CLASS`'s
     members at all anymore.
3. Two correctness bugs found and fixed along the way, worth remembering
   if this area gets touched again: (a) `Keyboard_Input_Enabled`
   (toggled by `TOOL_TASK_RUNNER` automations, threaded through
   `process()`/`handle_instance_tools()`/`dispatch_tool_call()`) was a
   plain `bool&` read/written on two different threads once keyboard
   reading moved to the worker - now `std::atomic<bool>&`. (b)
   `ollama_system::input()`'s submission branch has to clear
   `comms.stop_requested` too, not just `comms.send` - a real Enter
   keypress sets both `INTERRUPTED` and `ENTER_PRESSED` together
   (`KEYBOARD_INPUT::keyboard_input()`, user_io.cpp), and if only `send`
   gets cleared, a stale `stop_requested` from that same keypress can
   fire on a *later* tick once `is_processing` becomes true - aborting
   the response that keypress itself just started.

### What we built today (2026-08-28): AUDIO_CONTROL_CLASS folded into IO_WORKER_CLASS, COMMS renamed, sidetrack disconnected

The trigger: `AUDIO_CONTROL_CLASS`'s own coupling, called out but deliberately
left alone in the 2026-08-26 entry above ("the worker just became the sole
poller of `popVocaEvent()`... not a relocation of `voca`/`tts` themselves").
This time it actually moved.

1. **`AUDIO_CONTROL_CLASS` is gone.** `TextToSpeech`/`Voca` (formerly
   `tts.hpp`/`.cpp`, `voca.hpp`/`.cpp`) are declared and defined directly in
   `io_worker.h`/`.cpp` now, as `IO_WORKER_CLASS`'s own private `tts`/`voca`
   members - nothing outside that one file touches either. Both are
   constructed right before `thread_main()` sets `RUN = true` and torn down
   right after its `while(RUN)` loop exits, not for the object's whole
   lifetime - Voca's whisper-model load/mic-thread startup and TextToSpeech's
   own worker-thread startup all happen on the worker's background thread as
   a result, not blocking whoever calls `thread_start()`. The old
   `AUDIO_CONTROL_CLASS` background thread (polling `tts.isSpeaking()` to
   pause/resume Voca, `adjust_audio_files()`) is gone too - that check now
   just rides `thread_main()`'s existing ~20ms tick instead of its own
   500ms one.
2. **`COMMS` renamed** (`comms.h`): `response_buffer`/`thinking_buffer`/
   `log_buffer` → `INPUT_FROM_LLM`/`INPUT_FROM_THINKING`/`INPUT_FROM_SYSTEM`;
   `send`/`submitted_line`/`stop_requested`/`exit_requested` →
   `ENTER_PRESSED`/`INPUT_FROM_USER`/`INTERRUPTED`/`EXIT_REQUESTED`, matching
   `KEYBOARD_INPUT`'s own field names one-for-one since these are relayed
   straight from it; gained `IS_TYPING` (not yet consumed anywhere). `audio`
   and `tts_buffer` are gone from `COMMS` entirely - no more per-instance
   pointer to a speaker.
3. **`IO_WORKER_CLASS` gained two private `COMMS` copies** - `comms_buffer`
   (renamed from `staged`) and a new `comms_buffer_audio`. `exchange()` fans
   one drain of the real `comms` out into both (`+=`, then a single clear on
   the source) so the screen (`comms_buffer`, drained by `get_response()` on
   the worker's own thread) and TTS (`comms_buffer_audio`) never race each
   other for the same `INPUT_FROM_LLM`/`THINKING`/`SYSTEM` text.
4. **TTS chunking moved out of `ollama_system::write_to_tts()`** (deleted,
   along with the `comms.tts_buffer` it drained and its punctuation/length/
   generation-finished heuristic) **into `IO_WORKER_CLASS::thread_main()`**,
   gated on `tts->isSpeaking()` instead: once idle, flush whatever's
   accumulated in `comms_buffer_audio.INPUT_FROM_LLM` to `speakAsync()` and
   clear it. That field doubles as its own accumulator (nothing else reads
   it), so no separate buffer was needed - a `tts_buffer`/`stt_buffer` pair
   was tried first and undone once this became clear.
5. **`display_with_ncurses()` takes `(input_from_user_echo, comms,
   tool_names)`** now, not `(key_input, tool_names)` - `input_from_user_echo`
   is a new `IO_WORKER_CLASS` member, a live per-tick mirror of
   `key_input.LINE` for showing what's currently being typed; `comms` (passed
   `comms_buffer`) is threaded through but not yet read inside the function.
6. **Voice transcripts write straight into `comms_buffer.INPUT_FROM_USER`/
   `ENTER_PRESSED`** now, instead of staging through `key_input.LINE`/
   `ENTER_PRESSED` first the way typed input still does - STT lives inside
   this worker's own `thread_main()`, so there's no reason to detour through
   `key_input` for it.
7. **Sidetrack disconnected from `IO_WORKER_CLASS` entirely** -
   `thread_start()`/`thread_main()` no longer take a `SIDETRACK_CLASS&` at
   all - and every sidetrack call in `main.cpp` is commented out, ahead of
   the rewrite below. `SIDETRACK_CLASS sidetrack;` itself is still declared
   there (harmless - non-trivial constructor, no unused-variable warning).
8. **Known gaps accepted for now, not fixed**:
   - Background tasks (`spawn_background_task()`) and sidetrack have no TTS
     path at all - `COMMS::audio` is gone, and `comms_buffer_audio` only
     exists inside `IO_WORKER_CLASS`, fed only by the main chat's own
     `exchange()` call.
   - Sidetrack's own generated text no longer reaches the screen (its
     `pull_output()`'s only caller, in `thread_main()`, was removed).
     **Done 2026-09-04 (found already resolved during a later audit)**:
     resolved as a side effect of `run_second_guess()` (sidetrack.cpp,
     2026-08-30) deliberately reusing the main chat's own real `comms`
     instead of an isolated one - its thinking/response text now reaches
     the screen (and TTS) for free via the existing `exchange()`/display
     path, same as the main chat's own output, with no dedicated wiring
     needed. See `run_second_guess()`'s own entry below for the reasoning.
   - `IO_WORKER_CLASS::exchange()` still takes an `ollama_system& chat_ref`
     parameter as a placeholder, purely because `TOOL_BASE::register_tool
     (ollama_system&, json&)` (every `TOOL_*` class, `tools.h`/
     `remote_tools.h`) hard-requires one for building the tools-panel's
     `tool_names` - untangling that is part of the move below.
     **Done 2026-09-04 (found already resolved during a later audit)**:
     `IO_WORKER_CLASS::exchange()` (io_worker.cpp) now takes only
     `(COMMS&, std::vector<std::unique_ptr<TOOL_BASE>>&)` - the
     `ollama_system& chat_ref` placeholder is gone, exactly as the
     COMMS-ownership-move entry below (Done 2026-08-29) describes.
   - Everything above got to a clean `-Wall -Wextra -Werror` build (verified
     2026-08-28) - but only static analysis, not real usage, beyond a quick
     smoke-test session that surfaced and fixed an unrelated pre-existing
     issue (two orphaned `presence` remote-tool client processes, killed;
     see `olli_presence_flapping_fix.md`-style notes if that recurs).

### Sidetrack rewrite + COMMS ownership move

Two-part plan, in order:

1. **Done 2026-08-29: moved `COMMS comms` off `ollama_system` entirely,
   onto `main_process()` (`main.cpp`) instead.** Every `ollama_system`
   method that used to touch `this->comms` internally (`send()`,
   `process()`, `input()`, `jump_input()`, `integrate_tool_result()`,
   `handle_instance_tools()`, `dispatch_tool_call()`) now takes a `COMMS&`
   parameter instead, threaded all the way down through `TOOL_BASE::
   check()`/`monitor_tool()` and every concrete override (`tools.cpp`,
   `remote_tools.cpp`) - same pattern `tools_list` already used. `send()`
   dropped its old `user_input` string parameter entirely; it now reads
   `comms.INPUT_FROM_USER` instead, so every caller sets that field first
   (`comms.INPUT_FROM_USER = prompt; send(tools_list, comms, role);`).
   `background_tasks` changed from `vector<unique_ptr<ollama_system>>` to
   `vector<pair<unique_ptr<ollama_system>, unique_ptr<COMMS>>>` so each
   background task-runner automation instance gets its own real,
   persistent `COMMS` too (not a throwaway) - `unique_ptr<COMMS>`
   specifically, not a bare `COMMS`, both because `COMMS` holds a
   `std::atomic` member (no copy/move constructor, can't live by value in
   a vector) and because `spawn_background_task()` hands out a `COMMS&`
   that a reallocating vector would otherwise dangle. Found and fixed one
   new real race along the way: `ollama_system::input()`'s `chat_thread`
   has to write the submitted text into the shared `comms.INPUT_FROM_USER`
   right before calling `send()` (since `send()` no longer takes it as a
   parameter) - now locked under `output_buffer_mutex` on both sides
   (`olla.cpp` and `IO_WORKER_CLASS::exchange()`'s own relay, io_worker.cpp),
   since a real second writer (`exchange()`, main thread) touches the same
   field. `IO_WORKER_CLASS::exchange()` also dropped its `ollama_system&
   chat_ref` placeholder entirely - `register_tool()`'s `ollama_system&`
   parameter turned out to be unused by every real implementation, so the
   tools-panel's name list now reads each tool's own `TOOL_BASE::
   tool_functions` (populated by `register_tool()` itself) instead of
   re-deriving names by calling `register_tool()` a second time just for
   display.
   - **One deliberately deferred gap: `ollama_system::log()` is currently
     a no-op stub** (`olla.cpp`) - `comms.log()` no longer exists (COMMS::
     log() was removed, replaced everywhere else by a direct
     `comms.INPUT_FROM_SYSTEM +=` append), and threading `COMMS&` through
     every one of `log()`'s many call sites (`tools.cpp`, `remote_tools.cpp`,
     `main.cpp`, `olla.cpp` itself) was set aside rather than done as part
     of this move. Revisit next time system messages are being worked on -
     same pattern as `integrate_tool_result()`: `void log(COMMS& comms,
     const std::string& text) { std::lock_guard<std::mutex> lock
     (output_buffer_mutex); comms.INPUT_FROM_SYSTEM += text; }`, locked
     since `log()` could in principle be called from `chat_thread` (inside
     `send()`) as well as the main thread.
2. **Done 2026-09-04 (found already resolved during a later audit, not
   fixed in response to this entry): sidetrack rewritten from scratch**
   against the real COMMS-ownership shape, rather than retrofitting the
   pre-rework design described in [the background sidetrack thread section
   of README.md](README.md). `sidetrack.h`/`.cpp` are no longer wrapped in
   `#if 0` - `SIDETRACK_CLASS` is a real, working class (no background
   thread; `check()` is called once per tick from `main.cpp`'s main loop,
   non-blocking except for the deliberately-deferred synchronous
   consolidation call noted below), with `run_consolidation()`/
   `run_second_guess()`/`run_clear_context()`/`persistent_time_checks()`
   all implemented - see the two Done entries just below (2026-08-30) for
   the detail on the two biggest pieces. Its screen output and TTS path
   both got re-wired as part of that same work: `run_second_guess()`
   deliberately reuses the main chat's own real `comms` rather than an
   isolated one (see its own entry below), so sidetrack's thinking/response
   text now reaches both the screen and TTS for free via
   `IO_WORKER_CLASS::exchange()`'s normal drain of that shared `comms` -
   no separate `IO_WORKER_CLASS::speak()` wiring needed after all.
3. **Done 2026-08-30: `run_consolidation()` (sidetrack.cpp) implemented and
   working**, tested against a real Ollama server via a standalone harness
   (`../olli_consolidation_test/`, outside the real build - see its own
   `build.sh`/`test_consolidation.cpp`; deliberately avoids linking
   whisper/ncurses/portaudio, only needs curl+pthread, since only 4 unused
   `user_io.cpp` symbols are ever referenced by this code path -
   `stub_ui.cpp` no-ops them). Bucket-by-`consolidation_level`, then per
   level: once it holds more than `keep_count`
   (`PROPS.consolitation_starts_starts_at`, now 30) messages and the
   overflow is at least `trigger_count` (`PROPS.consolitation_sizes`, now
   12), the entire overflow gets replayed onto a dedicated throwaway
   `ollama_system` (`SIDETRACK_CHAT_INSTANCE`, model/host/port only - no
   thinking/streaming/disk-saving/tools) and squashed into one summary
   message via a single `system`-role trigger prompt, promoted to the next
   level up - cascades through multiple levels in one `run_consolidation()`
   call if a promotion pushes the next level over its own threshold too.
   `ollama_system::replace_history()` added (same in-memory-only,
   caller-calls-save_history()-separately pattern as `clear_history()`/
   `clear_history_keep_protected()`) for installing the rebuilt vector back
   into `main_instance.history` at the end.
   - **Real bug found and fixed while testing**: the overflow slice can't
     just be cut at a raw count - level 0's raw messages aren't a fixed
     2-message-per-turn shape once a tool call is involved (`user`,
     `assistant`, `tool`, DIRECTOR_NOTE `system`, `assistant` - 5 messages,
     not 2), so a slice ending mid-exchange leaves a dangling unanswered
     `user`/`tool` message right next to the trigger prompt - confirmed
     this made the model narrate the dangling question instead of
     summarizing anything, or (worse, more silently) confidently "answer"
     just that trailing question while dropping every other topic in the
     batch. An even-count rounding rule was tried first and wasn't enough
     (parity shifts after any odd-length tool exchange) - fixed for real by
     shrinking the slice until it ends on a completed `assistant` turn,
     content-based rather than count-based (level 0 only; levels above 0
     are always self-contained `system`-role summaries with no such
     pairing to worry about).
   - **`tool`/DIRECTOR_NOTE messages get flattened, not filtered, when
     replayed for summarization** - deliberately not dropped from what
     gets consolidated (that would repeat the exact "erasing tool-call
     evidence" bug from 16ab453, just via consolidation exclusion instead
     of early deletion), but a bare `tool`-role message has no meaning to
     the API without the preceding `assistant` tool_calls entry that isn't
     being replayed, so it's relabeled to `user` with a `"[Tool result]:
     "` text marker instead. DIRECTOR_NOTE (`system`-role, matched by its
     literal `"[DIRECTOR_NOTE]"` prefix) is dropped entirely rather than
     also flattened - it's redundant with the `tool` message right before
     it (`integrate_tool_result()` embeds the exact same raw result
     verbatim). Any other `system`-role message at level 0+ is our own
     past promoted summary, not a DIRECTOR_NOTE - replayed unchanged.
   - **Known quality gap, not yet fixed**: when a squashed batch spans
     several unrelated topics, the resulting summary tends to only cover
     the *last* topic in the batch, silently dropping the others, rather
     than covering the whole thing - seen with both a 14-message and a
     19-message multi-topic batch in testing. Graceful, not corrupting
     (only ever affects already-aged-out material, the newest `keep_count`
     messages always stay at full fidelity regardless) but does undermine
     consolidation's actual point if it's this lossy - likely needs a
     stronger trigger prompt (e.g. explicitly asking it to cover every
     topic present, not just summarize) rather than a code change. Revisit
     before relying on long-lived consolidated history for anything that
     matters.
   - **Done 2026-08-30: wired into `check()`** - `run_consolidation()` is
     now actually called every tick, no longer just reachable via the
     test-only `force_consolidation()` hook (sidetrack.h). It still runs
     synchronously, blocking, directly on the main thread whenever it
     triggers - the class comment in sidetrack.h says `check()` is meant to
     stay non-blocking, which this doesn't honor - but deliberately left
     that way for now: idle-gated, fast in practice (~8-11s for a large
     stress-test batch), so not worth the added complexity of threading it
     at this point. Revisit if it ever proves disruptive in real use.
4. **Done 2026-08-30: `run_second_guess()` (sidetrack.cpp) implemented and
   wired into `check()`.** After a real assistant reply lands, waits
   `SECOND_GUESS_WAIT_TIME` (2s), then asks a thinking-mode
   `SIDETRACK_CHAT_INSTANCE` (real `tools_list`/`CLASS_SYSTEM*` passed in,
   so it can actually dispatch a tool, not just talk about one) "More
   needed to be done or said? Respond DONE if not." If not `DONE`, asks a
   follow-up "Go ahead - say or do what needs to happen." and commits
   whatever comes back as a new `assistant` message onto `main_instance.
   history` - marked with `"..."` if interrupted mid-answer rather than
   discarded. Uses `SIDETRACK_CHAT_INSTANCE`'s own `chat_thread`/
   `is_processing` (same async mechanism `ollama_system::input()` already
   uses for the main chat) so `run_second_guess()` can poll tick-by-tick
   instead of blocking; each "waiting" stage calls `handle_instance_tools()`
   every tick (same shape `process()`'s own background-task handling uses)
   so a tool call gets genuinely dispatched and narrated, not just
   requested.
   - **Deliberately reuses the main chat's own `comms`, not an isolated
     one** - initially built with a separate `second_guess_comms` (plus
     matching plumbing through `check()`, `main.cpp`, `io_worker.cpp`) to
     dodge a narrow collision risk on `comms.INPUT_FROM_USER`/`INTERRUPTED`
     between a real user submission and second-guess's own internal
     prompts, but reverted at the user's explicit direction: "comms is the
     backbone of the io that gets to and from the user... the only reason
     to circumvent it is if the user shouldn't be seeing it" - see
     [[olli-collaboration-style]]. Accepted the collision risk; bonus from
     reverting: thinking/response text reaches the screen for free via the
     existing `exchange()`/display path, no extra wiring needed.
   - **`comms.INTERRUPTED` is read-only everywhere in this function, never
     cleared** - it's the real, shared main-chat comms now, and the actual
     owner of clearing it is `ollama_system::input()` (gated on
     `is_processing`, olla.cpp) - clearing it a second time here could race
     with that and swallow a real interrupt to the main chat.
   - **Two independent streaming gates added to make DONE-suppression
     possible**: `OLLAMA_SYSTEM_PROPERTIES::stream_thinking` (new, alongside
     `stream_output`, both default `true`) - `send()` (olla.cpp) now uses
     Ollama's streaming API whenever *either* flag is on, and gates
     `comms.INPUT_FROM_LLM`/`INPUT_FROM_THINKING` independently inside the
     streaming callback, so a call can show its thinking live while
     suppressing its plain-text content (or vice versa) - needed because
     the DONE-check call's literal `"DONE"` answer was otherwise leaking
     onto the screen the same as any real content would. Learned along the
     way: this can only be prevented by never writing it to `comms` in the
     first place (`stream_output = false` for that one call) - clipping it
     out afterward doesn't work, since streaming writes happen live, chunk
     by chunk, during the call itself, well before any post-completion
     check could intervene.
   - **Known latent bug found, not yet confirmed as the cause of anything
     real**: `comms.INTERRUPTED` can get stuck `true` forever in a narrow
     case - `IO_WORKER_CLASS::thread_main()`'s voice-event handling
     (io_worker.cpp) sets `key_input.INTERRUPTED = true` unconditionally
     whenever a non-status voice event is popped, even if
     `voca_event.text` is empty (no transcript, e.g. some wake/listening
     event) - `ENTER_PRESSED` only gets set alongside it when there IS
     text. `comms.INTERRUPTED` only ever gets cleared by
     `ollama_system::input()`, gated on either `is_processing` or
     `ENTER_PRESSED` being true - if neither happens to be true at that
     exact moment, nothing ever clears it again. Always a latent
     possibility, harmless before since nothing else ever read the flag -
     now that `run_second_guess()`'s abort-before-starting check does,
     stuck-true here would permanently block it from ever leaving stage
     0/1. Suspected during one test session ("it's not going into second
     guess at all") but the user found it working again on a recheck, so
     unconfirmed as the actual cause - worth a real fix (e.g. only ever
     set `key_input.INTERRUPTED` alongside a real `ENTER_PRESSED`,
     matching how a real keypress already pairs them) if it recurs.
   - **Confirmed and fixed 2026-09-03.** This was the actual cause of a
     real, reproduced bug: interrupting mid-thinking-block during
     second-guess left `comms.INTERRUPTED` stuck `true` forever (exactly
     the narrow case above - a bare interrupt, no `ENTER_PRESSED`, while
     `chat.is_processing` was false since second-guess only ever runs once
     the main turn has already finished). Fixed in `sidetrack.cpp` at both
     read sites (`poll_second_guess_call()` and the abort-before-starting
     check in `run_second_guess()`) - each now clears `comms.INTERRUPTED`
     itself right after consuming it, safe because `main.cpp`'s loop always
     runs `chat.input()` before `sidetrack.check()` each tick, so main
     chat already had first claim on the flag that same tick if it needed
     it. A second, related bug found in the same investigation:
     `poll_second_guess_call()`'s own "done" check required
     `last_received.complete`, which is permanently `false` after an
     interrupt - stalled stage 3/5 forever on any interrupt mid-call
     (stage 4/6's own "handle an interrupted result gracefully" branches
     existed but were unreachable as a result). Fixed by dropping
     `complete` from that check entirely - `is_processing` false and
     `tool_calls` empty is enough to mean "this call is over," clean or
     not.
   - **Done 2026-09-16: the review instance never actually saw what it was
     reviewing - found and fixed.** `run_second_guess()`'s `stage == 2`
     block calls `SIDETRACK_CHAT_INSTANCE.clear_history()` and pushes only
     one system line ("You are reviewing your own last response to the
     user...") before asking "More needed to be done or said?" - no copy
     of the actual user question or olli's actual last response ever made
     it into that instance's own context, anywhere. Confirmed by grepping
     the whole file for any such copy - none exists in `run_second_guess()`
     (`run_consolidation()`, same file, does this correctly for its own
     purpose - `working_history = main_instance.history;` - second_guess
     just never did the equivalent). The review model was judging
     completeness of a response it had never been shown, which explains a
     full afternoon of live-found evidence from an exploratory test
     session the same day: a `check_timer` call for a label ("example")
     never mentioned anywhere, `set_hue_light` dimming all lights to 0%
     completely unprompted, an unprompted `check_presence`, an unprompted
     `set_thinking_mode` - all real remote/built-in tool calls (which is
     working as designed, see the 2026-08-30 entry above - the *access*
     was never the bug), fired with no basis in the actual conversation
     because there *was* no actual conversation in view.
     - **Fix**: after the `task_note` push, lock `history_mutex`, walk
       back from the end of `main_instance.history` to (and including) the
       last `"user"` message, and copy that whole exchange - the real
       question, any tool activity in between, the actual reply - into
       `SIDETRACK_CHAT_INSTANCE.history` before asking "More needed to be
       done or said?" (same idea as `run_consolidation()`'s own copy,
       just scoped to one turn instead of the whole conversation).
       ~15 lines, contained entirely to the `stage == 2` block.
     - **Verified live afterward**: 6 separate review cycles across a
       fresh real session, zero fabricated actions - every one either
       resolved `DONE` correctly or was cleanly interrupted by real
       activity. Caveat: none of those 6 cycles actually took the
       "not done -> do something" branch with the fix in place, so the fix
       to the DONE/not-done *judgment* is confirmed; the fix to the
       *action itself staying grounded once triggered* isn't independently
       confirmed yet - worth watching for over time, not fully closed out.
     - **Side effect found the same day, worth watching, not yet acted
       on**: now that the review genuinely has real content in front of
       it, the DONE-check call itself sometimes fully elaborates a
       hallucinated, out-of-persona continuation instead of answering
       cleanly with "DONE" - one real instance: fabricated additional "car
       maintenance tips... from reliable sources" not present in the real
       notes, continuing a real list's numbering as if extending it.
       Stayed private this time (that call has `stream_output = false` by
       design - confirmed via the `sidetrack-second-guess` debug tag
       rather than `chat`, meaning it never reached the screen), but it's
       the same fuzzy `starts_with(answer, "DONE")` check already known to
       be imprecise (see the markdown-wrapper-stripping fix above), just
       demonstrated in a more extreme form - full hallucinated content
       instead of just a decorated "DONE". Not yet investigated further.

### Task-runner rewrite (2026-09-02): state machine, live streaming, real tool access, leak fix

`TOOL_TASK_RUNNER::handle_tool()` (tools.cpp) rewritten from three separate
nested blocking `while` loops (one each for a plain command, `[[ENTER TO
CONTINUE]]`, and `[[ASK]]`, each spinning its own `io_worker.exchange()`
calls) into one flat `while` loop over an explicit `SCRIPT_STATE` enum
(`GET_COMMAND`/`EXECUTE_COMMAND`/`WAIT_RESPONSE`/`WAIT_ENTER`/`WAIT_ASK`/
`DONE`) - `instance.process()` and `io_worker.exchange()` each run exactly
once per tick regardless of state, mirroring the shape of `main.cpp`'s own
loop and `process()`'s existing PART 2 background-task poll. Several real,
previously-latent bugs found and fixed along the way:

- **`IO_WORKER_CLASS&` threaded through the tool-dispatch chain.** Added to
  `TOOL_BASE::check()` (and all four overrides: `TOOL_SET_THINKING_MODE`,
  `TOOL_WEB_SEARCH`, `TOOL_TASK_RUNNER`, `TOOL_REMOTE`), `dispatch_tool_call()`,
  `handle_instance_tools()`, `process()` (olla.h/.cpp, tools.h/.cpp,
  remote_tools.h/.cpp), and `SIDETRACK_CLASS::check()`/`run_second_guess()`/
  the file-local `poll_second_guess_call()` (sidetrack.h/.cpp), since
  sidetrack also calls `handle_instance_tools()` directly. `main.cpp` passes
  the real `io_worker` at both call sites (`chat.process(...)`,
  `sidetrack.check(...)`).
- **`Keyboard_Input_Enabled`/`disable_keyboard` special-case removed from
  `dispatch_tool_call()` entirely** (was: a hardcoded `tc.name ==
  "run_automation_task"` string check toggling a `std::atomic<bool>&`
  threaded through `process()`/`handle_instance_tools()`/
  `dispatch_tool_call()` purely for this one tool - flagged as a stopgap by
  its own TODO comment). No longer needed now that `TOOL_TASK_RUNNER` holds
  `io_worker` directly. Removing it also let `SIDETRACK_CLASS`'s own
  `second_guess_keyboard_enabled` - a deliberate fake placeholder so
  sidetrack's review instance could never touch the real keyboard state via
  the old mechanism - be deleted too, since sidetrack now gets the real
  `io_worker` reference instead (harmless today since nothing yet toggles
  keyboard-enabled state from `handle_tool()` - see the deferred item
  below).
- **Live streaming actually works now - two separate fixes needed.**
  (1) `EXECUTE_COMMAND` used to call `instance.send()` directly/
  synchronously - a blocking HTTP call, so the loop's own
  `io_worker.exchange()` couldn't run *during* a request, only after it
  fully returned. Now spawns `instance.chat_thread` (same pattern
  `ollama_system::input()` and `sidetrack.cpp`'s own
  `start_second_guess_call()` already use), so `WAIT_RESPONSE` can poll
  `!instance.is_processing` while `io_worker.exchange()` keeps flushing
  each tick. (2) Separately, `instance.PROPS.stream_output` was hardcoded
  `false` (present since before this rewrite too) - since that's the
  specific gate on whether streamed chunks reach `comms.INPUT_FROM_LLM` at
  all (`send()`'s streaming callback, olla.cpp), the model's actual answers
  never reached the screen regardless of fix (1) - only a trailing `"\n"`
  did. `stream_thinking`/`use_thinking` staying default-`true` meant
  reasoning text streamed live the whole time, masking this - easy to
  mistake for "streaming already works." Flipped `stream_output` to `true`.
  Confirmed live post-fix (weather-in-New-York answer visibly appeared on
  screen, previously invisible).
- **Automation instance now shares the caller's real `tools_list`, not a
  separately-built one.** Previously built its own via
  `populate_default_tools()` (thinking-mode/web-search/task-runner only) -
  since `TOOL_REMOTE` instances only ever get added to `main.cpp`'s own
  `tools_list` dynamically as devices register, and are `unique_ptr`-owned
  (can't exist in two vectors at once), the automation instance could never
  see or control any real connected device, and `TOOL_REMOTE::monitor_tool()`'s
  keep-alive ping never ran for it either. Confirmed live before the fix:
  "turn off all the lights" got a generic "I can't control smart devices
  directly" answer instead of an actual tool call. `instance.open()`/
  `send()`/`process()` all use the real `tools_list` now - also resolves a
  lifetime concern the old comment was reasoning about (the local
  `automation_tools_list` outliving its own scope via `instance` sitting in
  `chat.background_tasks` after `handle_tool()` returns; the real
  `tools_list` is already the same long-lived reference PART 2's cleanup
  pass uses).
- **`instance_comms` (from `spawn_background_task()`) now actually used** -
  was created but every `send()`/`process()` call used the *main* chat's
  own `comms` instead, so the automation's own I/O and the main chat's own
  were the same buffers. Now isolated: everything inside the loop uses
  `instance_comms`; only the pre-loop status line and the post-loop
  `chat.send_tool_result()`/`integrate_tool_result()` calls (intentionally
  reporting back to the real conversation) still use the real `comms`.
- **`chat.background_tasks` leak fixed.** `WAIT_RESPONSE` resets
  `instance.last_received.complete = false` after every command (including
  the last one, to distinguish a finished command from a still-in-flight
  one) - and nothing ever set it back to `true` afterward, so
  `ollama_system::process()`'s PART 2 (`is_finished = !is_processing &&
  last_received.complete && ...`) could never recognize a finished
  automation instance as done, and its `unique_ptr<ollama_system>`+`COMMS`
  just accumulated in `background_tasks` forever - present in the original
  pre-rewrite code too (same unconditional reset after every command),
  despite an inline comment claiming "the very next completion check below
  erases it." Fixed by explicitly setting `complete = true` once the whole
  script is done, right before returning - also clears
  `last_received.response` at the same time, otherwise PART 2's own
  separate "if the task produced a response, relay it" check would fire a
  second, redundant narration of the same completion
  `integrate_tool_result()` already reports.
- Live-tested end to end against `run system test` (streaming, `[[ASK]]`,
  `[[ENTER TO CONTINUE]]`, real tool dispatch, all confirmed via
  `debug_full_history.txt` timestamps). `run process resume` not yet
  exercised with the new loop.

**Deferred, not fixed:**
- No keyboard-enable/interrupt handling during an automation -
  `io_worker.key_input.PROPS.ENABLED` management was deliberately left out
  for now (manual workaround: don't type until a script step is actually
  asking). Two known consequences: a keystroke typed before `WAIT_ENTER`/
  `WAIT_ASK` sits stale in `instance_comms` and gets misread as the answer
  to whatever prompt is reached next; and `comms.INTERRUPTED` is never
  checked anywhere in the state machine, so there's currently no way to
  abort a running automation once started.
- Whether sidetrack's second-guess review should be suppressed after an
  automation-driven reply - confirmed it currently reviews them like any
  other assistant turn (`run_second_guess()`'s trigger is role-based, not
  source-based, so it can't tell), decided to defer the actual design call
  rather than fix it blind.

### TOOL_DELEGATOR revived (2026-09-03): consult_expert, recursion depth cap, two open issues found in testing

Was a commented-out design sketch (`tools.h`/`.cpp`, see git history for the
pre-revival version) - predates the COMMS refactor entirely, so its old
`register_tool(json&)`/`handle_tool(ollama_system&, ...)` signatures didn't
match anything callable, and it was pulled out of the `TOOL_BASE` hierarchy
as a result. Brought back in line with `TOOL_TASK_RUNNER`'s current shape:
spawns a sub-agent via `chat.spawn_background_task()`, seeds its persona via
`OLLAMA_OPENING` + `open(tools_list, chat.PROPS)` instead of hand-pushing a
system `Message`, drives it with the same `chat_thread`+polling-loop pattern
as everything else, and relays its answer via the modern 4-arg
`integrate_tool_result()`. Registered in `populate_default_tools()`
(`olla.cpp`) - live as `consult_expert` for the model to call like any other
tool. The sub-agent shares the caller's own `tools_list`, deliberately (not
the original's empty one - development had stopped before that mattered) -
it can actually act under its persona's judgment, not just talk about it.

- **`stream_output` ordering bug, fixed.** `open(tools_list, Properties)`
  does `PROPS = Properties` first thing (`olla.cpp`), so anything set on
  `instance.PROPS` *before* that call gets silently overwritten by
  `chat.PROPS`'s own value. Set `stream_output = false` *after* `open()`
  instead - deliberately off, since `integrate_tool_result()` always
  narrates the raw result back to the user afterward anyway, so streaming
  the sub-agent's own generation live just showed the same content twice
  (confirmed live: a poem streamed once raw, then pasted again verbatim
  inside the main persona's own reply - `[DIRECTOR_NOTE]`'s "report...
  without changing the facts/values it contains" wording taken literally
  for creative content). `TOOL_TASK_RUNNER::handle_tool()` sets
  `stream_output` before its own `open()` call too - likely the same silent
  no-op there, not fixed here, out of this task's scope.
- **Recursion depth cap added** (`delegation_depth` member, max 3,
  `tools.h`/`.cpp`). The sub-agent's shared `tools_list` includes
  `TOOL_DELEGATOR` itself, so a specialist can call `consult_expert` on
  itself - a *different* persona chaining in for a sub-problem is
  legitimate (presumably the original intent), but nothing stopped a
  persona from just re-asking itself the identical question with no new
  information. Confirmed live: one "design a mood for movie night" request
  recursed 6 levels deep before finally doing any real work, each hop a
  full blocking network round-trip. Reentrant guard, safe as a plain `int`
  (not atomic) since the whole chain runs synchronously nested on one
  thread - `handle_tool()`'s own wait loop blocks until its sub-agent
  finishes before anything else touches the object.
- **Open, not fixed - empty-response bug.** After a successful
  `set_hue_light` call deep in a recursive chain, `instance.last_received.
  response` came back empty even though real work had just completed,
  propagating "The expert subroutine failed to return a response." back up
  through every nesting level - the lights had actually changed, but the
  user was told they hadn't. Not yet isolated whether this needs deep
  recursion to trigger, or can happen on a single ordinary delegation that
  includes a tool call - the depth cap above stops the recursion but wasn't
  confirmed to fix this specific symptom (the very next test run avoided it
  via a different path: once blocked by the depth cap, the model just
  fabricated a plausible-sounding text answer instead of calling the tool,
  so the empty-response path never got exercised again either way).
- **Open, not fixed - remote-tool heartbeat starves during any tool-result
  narration, badly so during a deep delegation chain.**
  `TOOL_REMOTE::monitor_tool()` (`remote_tools.cpp`) is what pings a
  connected remote tool (e.g. `hue`) to keep it alive
  (`PING_INTERVAL_SECONDS=5`, `DEAD_TIMEOUT_SECONDS=15`, `remote_tools.h`) -
  called once per `process()` tick for every tool, which is fine during an
  ordinary wait loop. The actual gap: `integrate_tool_result()`'s own
  `this->send(tools_list, comms, "system")` (`olla.cpp`) is the one `send()`
  call site in the whole codebase that isn't wrapped in a background
  `std::thread` the way every other one is (`sidetrack.cpp`'s
  `start_second_guess_call()`, `TOOL_TASK_RUNNER`/`TOOL_DELEGATOR`'s own
  initial calls) - it blocks the calling thread for the entire network
  round-trip (observed regularly taking ~15s on its own, right at
  `DEAD_TIMEOUT_SECONDS`), during which nothing else runs, `monitor_tool()`
  included. Not delegator-specific - a single ordinary tool call is already
  marginal - but delegation's nesting stacks several of these blocking
  windows on top of each other, making it far more likely to actually trip.
  Confirmed live: the hue remote-tool connection went down mid-test during
  a long recursive chain.
  - Considered and set aside as too risky for now: threading
    `integrate_tool_result()`'s `send()` call itself, reusing the existing
    `chat_thread`/`is_processing` pair. Would likely "just work" for the
    main chat's own top-level flow (`process()` PART 3, `olla.cpp`, already
    tolerates `chat_thread` finishing on a later tick) but risks a real
    race in every nested wait loop that already polls that same pair for
    its *own* completion (`poll_second_guess_call()`, `TOOL_TASK_RUNNER`,
    `TOOL_DELEGATOR`) - a loop could sample `is_processing` in the brief
    gap between the tool-call-generating `send()` finishing and the
    narration `send()` being launched, and conclude "done" before the
    narration ever ran. Same shape as the empty-response bug above - not
    confirmed to be the same bug, but suspicious.
  - Preferred direction instead, deferred as a real cross-file change
    (touches `tools/PROTOCOL.md` and every remote tool's own heartbeat
    side, not just olli's): before a known-long blocking stretch, send
    connected remote tools an explicit "standing by, don't go away" signal
    instead of relying purely on the regular ping cadence - the remote side
    would need to extend its own dead-timeout expectation on receiving it
    rather than just resetting on real ping/pong traffic.

- **Separate remote-tool bug found and fixed the same session (2026-09-03):
  event/result race in `TOOL_REMOTE::check()` (`remote_tools.cpp`) -
  unrelated to the heartbeat-starvation issue directly above despite living
  in the same class.** `check()` and `monitor_tool()` both read off the
  same per-connection socket - `check()` blocks waiting specifically for
  the `"result"` matching its own call's `call_id`, `monitor_tool()`
  non-blocking-polls each tick for anything else (`"ping"`/`"event"`).
  Previously, if the remote tool pushed an unsolicited event (e.g.
  `tools/clock/clock.cpp` noticing a timer expired) at the exact moment
  `check()` was mid-wait, `check()`'s blocking read consumed that line
  first, saw it wasn't a matching `"result"`, and reported a garbled
  `"Error: unexpected response from remote tool."` - the event itself was
  silently lost rather than ever reaching `monitor_tool()`'s own handling.
  Confirmed live: a `check_timer` call failing this exact way right after a
  `[TIMER EXPIRED]` push landed moments earlier in `run system test`
  testing.
  - **Not a wrong-tool-selection issue** - `is_mine`'s check at the top of
    `check()` already confirms `tc.name` belongs to this specific
    connection before any of this runs, and a genuinely invalid request
    (e.g. a timer label that doesn't exist) comes back as a clean, real
    `"error"` result from the remote tool, handled by a separate branch -
    neither of those reach this code path at all.
  - **Fixed by turning `check()`'s single read into a small loop**, bounded
    by the same overall 5-second budget (shrinking each pass via
    `read_line_blocking()`'s own timeout parameter): a `"ping"` gets
    replied to and waiting continues; an `"event"` is handled inline (same
    narration/`tool_calls_this_turn`-reset/queued-action logic
    `monitor_tool()`'s own event branch already has, duplicated rather than
    extracted into a shared helper - deliberately kept to this one function,
    not touching `monitor_tool()` or the header) and waiting continues;
    anything else (malformed, a pong, a mismatched `call_id`) is logged via
    `DEBUG_LOG_CLASS` and waiting continues; only the real budget running
    out (or a broken write mid-loop) now ends in failure.
  - **Not empirically confirmed against a live collision** - correct by
    construction (any non-matching line is now handled rather than
    misread, before the loop can ever fall through to giving up), but the
    one test run after this landed didn't actually land an event during an
    in-flight call, so it didn't exercise the new code path either way.
    Considered adding a dedicated debug-log line inside the new
    `ping`/`event` branches specifically (so a future real collision would
    leave unambiguous proof it was caught, unlike today where only the
    fallback branch logs anything) - deferred, not done.

### Live crash caught and fixed: unsynchronized `tools_list`; build version display; task-runner file I/O (2026-09-05)

- **`tools_list_mutex` superseded 2026-09-15** - removed entirely as part of
  the `TOOL_WORKER_CLASS` rewrite (see the Tools rework section above). The
  race this guarded against structurally can't happen anymore: remote-tool
  state now lives in `tool_worker`'s own thread-local `tools_list`, reachable
  from outside only through its INTERUPTED/PROCESSING rendezvous, not a
  shared vector multiple threads could iterate/erase/push_back on at once.
  Root-cause analysis below is still accurate history, just describing a
  problem that no longer exists in the current design.
- **The crash.** A real, reproducible SIGSEGV, caught live with `gdb -p`
  attached to a running `ron` session (no core dump otherwise - apport
  skips unpackaged binaries). Backtrace landed in `ollama_system::send()`
  (`olla.cpp`), `tool->register_tool(*this, tools)`, with the loop's current
  `tool` showing `get() = 0x0` - a null `unique_ptr<TOOL_BASE>` mid-iteration
  over `tools_list`.
  - **Root cause: an unsynchronized data race on the one real `tools_list`**
    (`main_process()`'s local, `main.cpp`, passed by reference everywhere -
    `ollama_system::open/process/send`, `dispatch_tool_call`,
    `TOOL_DELEGATOR`/`TOOL_TASK_RUNNER::handle_tool`). Any spawned
    background instance (`consult_expert`, `run_automation_task`) drives its
    own `chat_thread` calling `send()`, which rebuilds the tool schema by
    iterating `tools_list` on that thread - concurrently with the *main*
    thread's own `process()` (PART 5, same file), which prunes any
    `TOOL_REMOTE` that just reported `!is_alive()` via
    `tools_list.erase(std::remove_if(...))`. A `unique_ptr` vector's erase
    moves elements (unique_ptr is move-only), so a concurrent iterator on
    another thread can land on a moved-from (now-null) element mid-shift -
    exactly the null dereference caught.
  - **Why it fires reliably, not just on a rare real disconnect:**
    `TOOL_REMOTE::check()` (the blocking call whenever the model actually
    calls hue/clock/presence) budgets up to 5 blocking seconds
    (`remote_tools.cpp`), during which `monitor_tool()` never runs for any
    *other* remote tool sharing `tools_list` - there's no dedicated
    heartbeat thread, ping/pong bookkeeping is entirely opportunistic,
    riding on whatever tick rate the currently-active call chain happens to
    produce. Chain a few tool calls (exactly what a multi-step task or a
    `consult_expert` detour does) and another tool's `last_received` can go
    stale past `DEAD_TIMEOUT_SECONDS` (15s, `remote_tools.h`) from pure
    starvation, triggering a `mark_dead()` → `erase()` on a connection that
    was never actually down - at the same moment a background `send()` is
    likely to be mid-flight. Self-inflicted timing, not a rare coincidence.
  - **Fix: `tools_list_mutex`** (new `inline std::mutex`, `olla.h`, same
    'inline'-not-'static' reasoning as `history_mutex` right above it - one
    shared instance across translation units, not one per). Guards exactly
    three sites: `send()`'s `register_tool()` loop, `process()`'s `erase()`
    (not the `monitor_tool()` loop immediately above it - deliberately left
    unlocked, since `monitor_tool()` can recurse back into `send()` on the
    same thread via a pushed event → `integrate_tool_result()` → `send()`,
    which would self-deadlock against a lock held across that whole loop),
    and `main.cpp`'s `push_back()` when a new remote tool connects (a
    `push_back` can reallocate the whole vector, same hazard as `erase`).
    Everywhere else `tools_list` gets touched (`dispatch_tool_call`'s
    lookup loop, `open()`'s one-time `configure()` pass, the display
    thread's tool-name list) only ever runs on the main thread, never
    overlapping a live `chat_thread` by construction, so left alone.
  - Confirmed fixed by reattaching gdb (`handle SIGPIPE nostop noprint
    pass` this time - the first attempt's `continue` stopped on the
    program's own deliberately-ignored `SIGPIPE` instead of the real crash)
    and reproducing the same trigger again with the fix in place: no
    second crash.

- **Build version, shown in the tools panel.** `OLLI_GIT_VERSION` (new
  `source/version.h`, generated by `GenerateVersionHeader.cmake` - a
  `configure_file()` call run via an `ALWAYS`-built custom target
  (`olli_version`, `CMakeLists.txt`), not `execute_process()` directly in
  the normal configure step, since that alone would only refresh on a
  fresh `cmake ..` and go stale after a plain `cmake --build .`) is
  `git describe --always --dirty` - content-addressed, not time-addressed:
  two people building the identical commit get the identical string, unlike
  a `__DATE__`/`__TIME__` stamp (also added, printed once at
  `main_process()`'s very start, kept alongside this rather than removed -
  cheap, harmless, and may prove useful for something else later).
  `ncurses_render_panel()` (`user_io.cpp`/`.h`) gained an optional `footer`
  parameter - claims `win`'s own last row, shrinking the scrollable
  viewport by one, so it can never collide with scrolled content. `win_tools`
  passes `"v." + OLLI_GIT_VERSION` (`TOOLS_PANEL_VERSION_FOOTER`); `tools_w`
  in `ncurses_layout()` widens past its 22-column base if that string
  wouldn't otherwise fit.

- **Task-runner file I/O: `[FILE_IN:name]` / `[FILE_APPEND:name]`.** New
  `read_file()`/`write_file()` (`helper_olli.h`/`.cpp` - the latter takes a
  trailing `bool append` so one function covers both overwrite and append,
  rather than two near-identical ones). Every task gets its own folder,
  `OLLI_DIRECTORY/files/<dir>` (`files_dir`, `TOOL_TASK_RUNNER::handle_tool()`) -
  a plain local, separate from `working_dir` right above it and from
  `working_dir`'s own lifetime: `working_dir` still gets `remove_all()`'d
  once the script finishes (unchanged), but `files_dir` is never cleaned up
  - anything `FILE_APPEND` writes there is meant to persist indefinitely.
  `<dir>` is `TASK_DIRECTORY` if the `.task` file set one, else `TASK_NAME`,
  either way passed through a new free function, `sanitize_path_segment()`
  (anonymous namespace, `tools.cpp` - a free function rather than a
  `TOOL_TASK_RUNNER` private method, since `advance_script_state()` needs it
  too and can't reach a class's private members): strips `/`/`\` outright so
  the result can never create or escape into a subdirectory, rejects a bare
  `".."`/`"."`/empty result, spaces → underscores. The same sanitizer runs
  on `FILE_IN`/`FILE_APPEND`'s own filename argument, so a script can only
  ever read or write flat filenames confined to its own folder - no nesting,
  no absolute paths, no `~`, no traversal out.
  - `[FILE_IN:name]`, on success, reads the file and feeds its content in as
    `current_input` (straight to `EXECUTE_COMMAND`, same as any plain
    line - no new wait-state needed, since unlike `[ASK]` the path is
    already known from the script text). On a missing/unreadable file, it
    doesn't abort - it falls back to the exact `WAIT_ASK` state `[ASK]`
    already uses (pause, show a request, take whatever gets typed/pasted as
    `current_input`, then continue the script normally), rather than ending
    the whole automation over one missing file.
  - `[FILE_APPEND:name]` appends `instance.last_received.response` (the
    previous line's output) to the file, creating `files_dir` first if
    needed, and continues immediately - same "no wait state" shape as
    `[PRINT]`. Deliberately plain concatenation for now, no separator
    between entries - confirmed in live testing that repeated runs blend
    together unreadably in the same file without one; left as-is per "keep
    it simple, complexity can always be added" rather than deciding a
    separator format unprompted.
  - `sample_scripts/resume_process.task` updated to use both: `[FILE_IN:resume.txt]`/
    `[FILE_IN:job_description.txt]` in place of the old
    `Ask the user for X.` + `[ASK]` pairs, `[FILE_APPEND:evaluation.txt]`/
    `[FILE_APPEND:cover_letter.txt]` added after each generation step. Live
    end-to-end test (real resume/job-description files, no restart needed
    between `.task` edits since it's reloaded fresh every call) surfaced two
    real content-quality issues worth a separate pass sometime: the model
    conflated three distinct, unrelated resume facts into one fabricated
    metric ("cut latency by 30%" attributed to the wrong project/company),
    and it manufactured a skill gap ("haven't used CMake") directly
    contradicting the resume's own Skills line - both propagated from the
    evaluation step into the cover-letter step once stated once, since it's
    one continuous conversation. Not an olli bug, but worth knowing this
    class of task is prone to it.

### Task-runner readability split; `#` comments; `[KEYBOARD_INPUT]`/`[TTS_OUTPUT]` toggles with auto save/restore (2026-09-07)

- **`tools_task_script.h`/`.cpp` split off from `tools.cpp`.** Purely a
  readability move, no behavior change: `advance_script_state()` and every
  `command_*()` function it dispatches to (`command_pause`, `command_ask`,
  `command_print`, `command_file_in`, `command_file_append`,
  `command_keyboard_input`, `command_tts_output`, `command_plain`,
  `command_get_command`, `command_wait_enter`, `command_wait_ask`,
  `command_execute_command`, `command_wait_response`) moved out to their own
  header/source pair as free functions (not `TOOL_TASK_RUNNER` methods -
  each takes exactly the references it needs, deliberately isolated from
  `chat`/`comms`/`task_manager`/`OLLI_DIRECTORY`), so the state machine's
  cases can be read and followed on their own instead of scrolling through
  `TOOL_TASK_RUNNER::handle_tool()`'s other ~1000 lines. `CMakeLists.txt`
  gained the new `.cpp` in `add_executable(olli ...)`.

- **`#` comment lines.** A parse-time filter in
  `TASK_SIMPLE_MANAGER::load_all_task()` (`tools_helper.cpp`): any line
  starting with `#` is skipped before it's ever pushed into `COMMANDS`, so a
  running script has no idea the comment ever existed - `advance_script_state()`
  needed no changes at all.

- **`[KEYBOARD_INPUT:on/off]` / `[TTS_OUTPUT:on/off]`.** New `COMMS` fields
  `ENABLE_KEYBOARD_INPUT`/`ENABLE_TTS_OUTPUT` (`comms.h`, both default
  `true`), set by the two new `command_keyboard_input()`/`command_tts_output()`
  functions parsing a plain `"on"`/`"off"` value off the command string.
  Deliberately **not** gated inside `IO_WORKER_CLASS::exchange()`
  (`io_worker.cpp`) - that function stays a complete, policy-free pass
  through in both directions; the two flags are just plain-copied from
  `comms` to `comms_buffer` there, same shape as the existing color-field
  copies right above them. The actual gating lives at the point each thing
  is produced/captured instead:
  - `thread_main()` syncs `key_input.PROPS.CHAT_INPUT_ENABLED` from
    `comms_buffer.ENABLE_KEYBOARD_INPUT` every tick, right before calling
    `keyboard_input()`. New plain `bool CHAT_INPUT_ENABLED = true` on
    `KEYBOARD_INPUT_PROPERTIES` (`user_io.h` - not atomic, unlike the
    existing `ENABLED`, since only the worker thread ever touches it).
    Inside `keyboard_input()` (`user_io.cpp`), every content-building branch
    (Enter, Ctrl+K/N/O, backspace, Alt+Enter, plain chars) is gated behind
    `PROPS.CHAT_INPUT_ENABLED`, and `INTERRUPTED = true` sits *nested inside*
    those same four guards rather than firing unconditionally - a full
    lockout by design, so a stray keypress while keyboard is off can't
    break a running script's cycle (confirmed: this was the one point of
    miscommunication while building it - first pass let `INTERRUPTED` fire
    regardless of the flag, corrected after clarifying the intent was total
    lockout, not just suppressing typed content). Ctrl+C/Tab/ESC-CSI parsing
    stay always-active regardless of the flag.
  - `ncurses_update_input_box()` (`user_io.h`/`.cpp`) takes a new
    `bool input_enabled` parameter and dims the input box under `A_DIM` when
    false, so a disabled keyboard is visually obvious ("ghosted") rather
    than silently inert. Called with `comms.ENABLE_KEYBOARD_INPUT` from
    `display_with_ncurses()`.
  - `thread_main()`'s TTS step checks `comms_buffer.ENABLE_TTS_OUTPUT`
    before calling `speakAsync()` - the text buffer itself is still always
    cleared either way, only the speaking is skipped.
  - **Auto save/restore around `[ASK]`/`[PAUSE]`.** Both inherently need a
    human to press a key regardless of the current keyboard setting, so
    rather than requiring a script to manually toggle `[KEYBOARD_INPUT]` on
    around every input-requiring command, `command_pause()`/`command_ask()`
    save the current `ENABLE_KEYBOARD_INPUT` value into a new
    `bool& keyboard_was_enabled` (threaded through `advance_script_state()`
    and every `command_*()` signature down from `TOOL_TASK_RUNNER::
    handle_tool()`'s local), force it on for themselves, and
    `command_wait_enter()`/`command_wait_ask()` restore the saved value once
    the wait completes. `command_file_in()`'s own `WAIT_ASK` fallback (when
    the file can't be read) does the same. Net effect: a script only needs
    one `[KEYBOARD_INPUT:off]` near the top; `[TTS_OUTPUT]` has no such
    auto-restore, since nothing about `[ASK]`/`[PAUSE]` inherently needs
    audio.
  - `sample_scripts/system_test.task` updated to demonstrate both: keyboard
    off for the whole run, TTS off for just the first section, `#` comments
    explaining why. Live end-to-end test confirmed working.

### Web-search links: suppressed a stray `std::cout`, then a real clickable-link popup (2026-09-07)

- **Bug: `TOOL_WEB_SEARCH` bypassing the comms channel.**
  `perform_actual_search()` (`tools.cpp`) had a leftover
  `std::cout << "[System] Result Found: " << make_clickable(link, title)`
  for each organic search result - a raw write straight to the terminal
  while ncurses owns the screen, invisible to `COMMS`/`OUTPUT_CLASS`
  entirely, corrupting the display. Removed outright: the same title/
  link/snippet already flows back to the model through the function's own
  `summary` return value, so nothing was lost. `make_clickable()` (the
  OSC 8 escape-sequence formatter it called) became dead code as a result
  and was removed too - a fresh copy was written locally in `user_io.cpp`
  for the popup below instead of sharing the old one, so that file doesn't
  need to depend on `tools.h`.

- **Investigated: can a link render as clickable straight in the ncurses
  chat panel?** A standalone test program (outside the repo) confirmed
  no - `waddstr()`/`addstr()` sanitizes unprintable control bytes
  (including the OSC 8 sequence's own ESC bytes) into visible caret
  notation instead of passing them to the terminal, so an inline link
  just shows as garbled escape text, worse the longer the URL. Plain bare
  URLs (relying on the terminal's own auto-linking of a `https://...`
  substring) were also ruled out for the same reason a raw
  `perform_actual_search` URL from a real API is long (query strings,
  session tokens) - inline, it breaks up the response text badly. The
  same standalone test then confirmed a fix: dropping out of curses mode
  entirely (`def_prog_mode()`+`endwin()`) and writing the OSC 8 sequence
  with a raw `std::cout` *does* render as a real, working clickable link
  (confirmed live - clicked it, it opened the page) - ncurses just never
  gets a chance to sanitize bytes it never sees.

- **The feature: `COMMS::WEB_LINKS` + Ctrl+L popup.** New
  `std::vector<std::pair<std::string, std::string>> WEB_LINKS` on `COMMS`
  (title, url pairs) - accumulate-then-drain, same shape as
  `INPUT_FROM_LLM`: `TOOL_WEB_SEARCH::perform_actual_search()`/
  `fetch_url_content()` (now taking `COMMS&`) push directly from the raw
  search/fetch result under `output_buffer_mutex`, not parsed back out of
  the model's own rewritten response text (which may paraphrase or drop
  them). Relayed on by `IO_WORKER_CLASS::exchange()` exactly like every
  other field there - a plain pass-through, no gating. The model's own
  tool description no longer tells it to emit a `CLICKABLE_LINK(url,
  text)` marker (the old, never-actually-converted format) - it's told to
  just refer to a source by name instead, since the real link is already
  shown separately.
  - `OUTPUT_CLASS::get_response()` drains `comms.WEB_LINKS` into a new
    `web_links` member - unlike the four string buckets it also drains,
    this one is never cleared afterward, since it needs to still be there
    whenever the popup opens, not just the tick it arrived on.
  - `display_with_ncurses()` appends a short `"[Links: [1] title, [2]
    title - Ctrl+L to open]"` notice right after the response text that
    surfaced them, in a new dedicated color (`PAIR_WEB_LINKS_NOTICE`,
    blue) so it reads as a UI hint rather than part of the assistant's
    answer. `web_links_shown_count` tracks how many entries have already
    been announced, so a link is never mentioned twice across ticks.
  - New `KEYBOARD_INPUT::SHOW_LINKS_REQUESTED`, set by Ctrl+L (byte 12,
    previously unused) the same read-and-cleared-by-caller way `Tab`/Page
    Up/Down already work. `IO_WORKER_CLASS::thread_main()` acts on it
    right after `get_response()` (so the popup always sees whatever just
    arrived that tick), calling the new
    `OUTPUT_CLASS::show_web_links_panel()`: drops out of curses mode,
    lists every `web_links` entry as a real OSC 8 link via raw
    `std::cout`, polls the same raw non-blocking stdin read the rest of
    input handling uses until a key is pressed, then resumes curses and
    forces a full redraw (`clearok(curscr, TRUE)`) to recover from
    whatever the raw prints did to the physical screen. Confirmed working
    live, colored notice included.
  - **Generalized 2026-09-10** into `COMMS::TOOL_ATTACHMENTS`
    (`vector<TOOL_ATTACHMENT>`, a `{type, label, content}` struct instead
    of a plain pair) - see "Exact-data side channel" under `tools/rag`'s
    entry (New tools, above) for why. `TOOL_WEB_SEARCH` now pushes
    `type="link"` entries; every relay/rendering spot named above
    (`exchange()`, `get_response()`, the notice, `show_web_links_panel()`)
    got the matching mechanical rename, with zero behavior change - still
    unconditionally renders every entry as a link, since nothing but web
    search populates it yet. The "document" type existing but not yet
    rendered as anything but a link, if one ever reaches display before
    that catches up, is the known gap to close before wiring an actual
    document producer through - see the RAG entry's own note on this.
  - **Display step done 2026-09-10** - closes the gap noted just above.
    See the RAG entry's own "Step 3" note (New tools, above) for the full
    detail: numbered selection in `show_web_links_panel()`, and a new
    `DOCUMENT_VIEWER` class (`source/document_viewer.h`/`.cpp`) for
    non-link attachments, including two real screen-corruption bugs found
    and fixed while building it.

### `thread_main()` reworked into three parallel per-channel comms copies; `COMMS` gained `operator=` (2026-09-10)

- **Why:** built as the prerequisite for a browser-driven interface (see
  "Remote access" below) - `IO_WORKER_CLASS::thread_main()`'s tick used to
  drain/display `comms_buffer` directly for keyboard/ncurses and a second
  `comms_buffer_audio` copy for TTS, each handled by its own bespoke
  logic. Adding a third channel (web) on that same shape meant
  generalizing the pattern first rather than bolting a special case onto
  it - went through several rounds of design correction before landing
  here (see this session's own conversation for the false starts: an
  accumulate-into-`comms_stt_tts` version that didn't match the intended
  shape at all, then a version that cleared `comms_buffer` too early and
  would have wiped what it had just handed the channels before display
  even ran).
- **The new shape:** three per-channel `COMMS` copies - `comms_keyboard`,
  `comms_stt_tts` (STT input + TTS output, one shared channel covering
  both directions of voice, replacing the old TTS-only
  `comms_buffer_audio`), `comms_web` - each snapshotted from
  `comms_buffer` (`comms_X = comms_buffer`) at the start of a tick. Each
  channel's own input source (`key_input.ENTER_PRESSED`,
  `popVocaEvent()`, `WEB_SERVER_CLASS::poll_input()`) writes into its own
  copy and hands the WHOLE copy back to `comms_buffer` as one unit
  (`comms_buffer = comms_X`) rather than a field-by-field merge - "comms
  is just a holding place," not something needing per-field merge logic
  at every call site. A second re-sync right before the display/speak/
  push step gives every channel the authoritative post-merge state, and
  only *then* is `comms_buffer`'s own screen/speech-direction copy
  cleared (`INPUT_FROM_LLM`/`THINKING`/`SYSTEM`/`TOOL_ATTACHMENTS`) -
  clearing any earlier would wipe what the first snapshot just gave the
  channels before they'd had a chance to use it. If `exchange()` hasn't
  picked up a still-pending submission yet when a new one arrives (same
  tick or a different channel racing it), it's appended onto
  `INPUT_FROM_USER` with a `\n` rather than dropped or overwritten - a
  deliberate behavior change from the old "don't stomp" guard, since two
  rapid submissions now both survive instead of the second one vanishing.
- **`display_with_tts()` is a new dedicated method**
  (`io_worker.h`/`.cpp`), replacing the old inline accumulate-and-speak
  block that read from `comms_buffer_audio` - now reads/clears
  `comms_stt_tts.INPUT_FROM_LLM` each tick into its own `tts_pending`
  accumulator (`comms_stt_tts` itself gets wholesale-overwritten every
  tick, so anything not yet spoken has to live somewhere that survives
  that independently), speaking once `tts` is actually idle, same pacing
  as before.
- **`COMMS` gained a real `operator=`** (`comms.h`) - needed because
  `std::atomic<bool> close_chat_log_requested` implicitly deletes it
  otherwise (a `-Werror=shadow`-style compiler error caught this
  immediately on the first build attempt). The new operator copies every
  other field and deliberately leaves that one alone - a standalone
  main-thread -> io-thread signal, never part of the round-trip.
- **`exchange()` simplified** - no longer fans a second copy
  (`comms_buffer_audio`) directly from the real `comms`; `thread_main()`
  now does that copying itself, locally, once per tick, before draining
  `comms_buffer`. Kept as a pure subtraction from `exchange()`, not a
  rewrite of it - the caller-facing contract (`comms` in, `comms_buffer`
  out) didn't change.
- Verified: full local session testing (keyboard, TTS speech, olli's own
  responses) confirmed working identically to before the rewrite - this
  was a pure internal restructuring, no user-visible behavior change on
  its own. Stale comments left behind in `main.cpp`/`olla.h`/`olla.cpp`
  still describing the old `comms_buffer_audio`/`exchange()`-fans-it-
  directly shape were cleaned up in the same session once noticed.

## Voice (Voca)

- Wake word is "olli" (`findWakeWord()`/`findSleepTrigger()`, now in
  `io_worker.cpp` - see "What we built today (2026-08-28)" below) - done, no
  longer "voca".
- **Interrupt-burst spam right after a fresh session starts - root-caused
  2026-09-16, fix deferred.** Confirmed live in a real `debug_full_history.txt`:
  interrupting olli (a real spoken interrupt phrase) while it's speaking -
  seen specifically while `sidetrack-second-guess`'s own TTS/thinking is
  active, early in a session - produced **11 separate
  `"interrupted mid-response - stopping"` log lines in ~2.2 seconds**
  (120-500ms apart), instead of one clean interrupt. Confirmed by the user
  to reproduce reliably as "the first interrupt of a session," then never
  again for the rest of that same session.
  - **Root cause, traced through real code, not the `comms.INTERRUPTED`-
    stuck-true bug this looks like at first glance (that one's the
    opposite failure - stuck permanently `true`; already fixed 2026-09-03,
    see "Sidetrack rewrite" above) and not `io_worker.cpp`'s `onInterrupt`
    callback pushing an empty-text `VOCA_EVENT` either (`io_worker.cpp:
    967-973`) - that's deliberate design for a pure "stop now" signal, not
    a bug.** The real chain: `busy_` (`Voca`, `io_worker.h:200`) means "TTS
    is currently speaking," toggled by `adjust_audio_files()`
    (`io_worker.cpp:809-831`) via `voca->pause()`/`resume()` purely so Voca
    doesn't transcribe olli's own voice coming out of the speakers.
    `handleTranscript()`'s interrupt branch (`io_worker.cpp:719-724`) fires
    `onInterrupt` on *any* transcript segment that matches an interrupt
    phrase while `busy_` is true - with no debounce. If TTS audio takes a
    little while to actually finish draining out of the audio device after
    `stop_speaking()` is called (buffered samples still playing), the mic
    keeps picking up audio during that drain window, whisper keeps
    producing new segments, and each one that still matches (or mishears
    olli's own trailing audio) re-fires `onInterrupt` again - a burst, not
    one clean signal. Matches the observed pattern: happens during a real
    interrupt while TTS is speaking, stops once TTS audio actually finishes
    draining and `resume()` clears `busy_`.
  - **Not yet explained: why only the *first* interrupt of a session.** If
    the re-fire were purely about drain-window timing, it should reproduce
    on every interrupt, not just the first. Leading guess, unconfirmed -
    one-time startup latency in the audio pipeline on `TextToSpeech`'s very
    first utterance (device/stream init, first-call buffering) that later
    calls don't pay. `TextToSpeech`'s own `stop()`/`isSpeaking()` haven't
    been read yet to confirm.
  - **Proposed fix, agreed but deliberately not yet implemented (deferred
    at the user's request, 2026-09-16):** a simple debounce, not a chase
    of the exact timing cause - a new bool (e.g.
    `interrupt_already_signaled_`) on `Voca`, set the first time
    `handleTranscript()`'s interrupt branch fires `onInterrupt` during one
    busy period, checked before firing again, cleared in `resume()` so the
    next real busy period starts fresh. Contained to `io_worker.h`/`.cpp`,
    fixes the burst regardless of which subsystem is actually slow to
    drain.

- **TTS markdown filtering + emphasis (2026-09-29) - built, NOT yet
  live-tested by ear.** olli was reading `**thingymabob**` aloud as
  "asterisk asterisk...". Root cause: `tts_filter()` (`stringthings.cpp`)
  already existed but its only call was dropped in b6f456a when
  `AUDIO_CONTROL_CLASS` was folded into `IO_WORKER_CLASS` - restored in
  `display_with_tts()`. Extended it to handle links, bare URLs (site name
  only), tables, emoji, code blocks ("code block"), and `_` -> space
  instead of erased. Added SSML emphasis/pauses (`espeak-ng -m`): bold ->
  `<prosody pitch="+15%" rate="90%">`, italics -> `<emphasis>`, headings ->
  500ms break, paragraphs -> 300ms break; literal `&<>` escaped. New
  `tts_hold_point()` holds back an unfinished construct at the end of a
  streamed chunk (1.5s timeout fallback). See README "How it works" for
  the full table. Verified: builds clean, filter unit-tested on sample
  strings, espeak-ng accepts the SSML without speaking the tags (phoneme
  output identical to plain text). **To test live:** ask for a reply with
  bold words, a link, a list, and a heading; check bold isn't too strong
  or too subtle (tune `kTtsBoldOpen`), and that nothing gets stuck or
  delayed at the end of a reply.
  - Known, accepted: every `|` becomes a comma even outside tables;
    espeak-ng is silent on `<`/`>` ("x < 5" is heard as "x 5") -
    pre-existing espeak behavior, could map to "less than"/"greater than"
    if wanted.
- **TTS issues noticed while reading the code (2026-09-29), not fixed -
  the user deferred these, unverified, from reading only:**
  - An interrupt ("stop talking") calls `stop_speaking()` but never
    clears `tts_pending` - the same tick's `display_with_tts()` sees TTS
    idle and speaks the backlog anyway.
  - `TextToSpeech::speak()` resets `stopRequested_ = false` on entry, so a
    `stop()` landing between the worker popping an item and `speak()`
    taking its lock is lost and that item plays in full.
  - First chunk of a reply is often just a token or two (TTS is idle, so
    it's sent right away), then a pause while the rest accumulates.
  - Voca resumes the instant aplay exits - no echo-tail guard like
    `kBeepMuteGuardSec` for beeps - and `speaking_` briefly drops false
    between queued chunks, which could flap Voca pause/resume.

## Remote access

- **Done 2026-09-10: a browser-driven web interface**, alongside (not
  instead of) the local terminal - answers the "expose an API" item this
  entry used to be. New `WEB_SERVER_CLASS` (`source/web_server.h`/`.cpp`)
  owns a `cpp-httplib` `httplib::Server` and its own accept/serve thread
  (unavoidable - sockets can't be polled synchronously inside
  `thread_main()`'s ~20ms tick, same reasoning Voca's capture/transcribe
  threads and `TextToSpeech`'s own worker thread already rely on).
  Listens on **port 47602** (separate from the remote-tools protocol's
  47601, see `tools/PROTOCOL.md`), bound `0.0.0.0` rather than
  loopback-only, since the whole point is LAN reach - no authentication,
  trusted home LAN only, same trust boundary as remote tools. Built on
  top of the `comms_web` channel added to `IO_WORKER_CLASS::thread_main()`'s
  per-channel rework (see "Display / OUTPUT_CLASS" above) -
  `display_with_web()`'s signature deliberately matches
  `display_with_ncurses()`'s in full (not just what phase 1 actually
  uses) so growing toward feature parity later doesn't need the call
  site touched again.
  - **The page**: one self-contained HTML/JS/CSS string (`GET /`, no
    external assets, no build step, no framework) - a scrolling
    transcript, an input box, `EventSource` against `GET /events`
    (Server-Sent Events) for live updates, `fetch()` `POST /input` on
    send. Streamed chat text accumulates into one growing element per
    turn rather than one `<div>` per chunk - the first version got this
    wrong (a `<div>` is block-level, so every streamed chunk forced its
    own line) and needed a live-tested fix.
  - **Thinking display matches ncurses' own floating box behavior**
    (`display_with_ncurses()`'s `win_thinking`, `user_io.cpp`) rather
    than inlining into the transcript, after an initial version that put
    it inline got corrected: a separate floating box in the upper-right
    corner, closes the moment the real reply starts (not on a
    thinking-side timeout - same signal ncurses uses,
    `in_thinking_block`/`chat_response` in `user_io.cpp`), lingering ~2s
    first (`THINKING_BOX_LINGER_MS` mirrored in JS) before disappearing.
    A first pass of this also had a scroll bug - scrolling the wrong
    (non-scrollable) inner element instead of the actual scrollable
    container - caught live and fixed.
  - **Tools panel**: a right-side list of currently-registered tools,
    kept as current STATE rather than an append-only stream -
    `WEB_SERVER_CLASS::push_tool_names()` only broadcasts on an actual
    change, but a brand-new `/events` connection always gets the current
    list once regardless (forced via `tool_names_dirty_`), so a
    freshly-opened tab isn't stuck waiting for the next change to see it
    - confirmed live with back-to-back connections.
  - **Links render as real clickable `<a>` tags** - simpler than
    ncurses' own `[Links: ...]` notice + Ctrl+L popup dance, since a
    browser doesn't have ncurses' OSC-8-escape-stripping problem (see the
    web-search links entry, Display section above).
  - **Deliberately deferred for now** (flagged as later work, not
    forgotten): live-typing echo (`input_from_user_echo` - would need the
    page posting on every keystroke, not just on submit, real added
    scope rather than just filling in an existing parameter); scroll/
    focus-cycle parity (a browser already scrolls its own transcript
    natively, so `scroll_request`/`focus_cycle_requested` may not even
    need a real equivalent); auth (explicitly out of scope - trusted home
    LAN only); real multi-tab support (the output/tools-panel queues are
    single shared buffers, not per-connection - built for the expected
    one-viewer-at-a-time case, a second simultaneous tab can occasionally
    race the first for the same pending chunk).
  - Verified live end-to-end: connected from a separate Windows machine
    on the LAN (after finding/fixing a `ufw` firewall block on the olli
    host - a connection timing out rather than being refused was the
    tell), full round-trip chat confirmed working, thinking box and tools
    panel both confirmed against a real running session, not just
    compiled.
  - **Done 2026-09-12: cross-channel echo, interrupt parity, per-instance
    colors, keyboard-disable parity.** A real bug found via live use: a
    line typed/spoken via keyboard or STT never showed up in the web
    transcript, and (less obviously) STT input never showed up in the
    *terminal's own* transcript either - `output.user_input` (the bucket
    `display_with_ncurses()` reads for "what the user typed/said") was
    only ever written to by keyboard's own merge step, despite a comment
    on it already saying "echo... once, uniformly for typed and voice
    input." Fixed by adding the same echo to STT's and web's merge steps
    too, plus a new `WEB_SERVER_CLASS::push_user_message()` (a `user` SSE
    event) relaying keyboard/STT submissions into the browser - never the
    other direction, since the browser already echoes its own submission
    instantly, client-side, on `send()`.
    - **Interrupt parity**: at the terminal, just starting to type stops
      TTS/generation (`KEYBOARD_INPUT::keyboard_input()`'s "any keystroke
      sets `INTERRUPTED`", `user_io.cpp`). The web page can't mirror that
      literally without live-syncing every keystroke (the live-typing
      echo already ruled out as unnecessary), so it does the same thing
      at a coarser grain instead: one `POST /interrupt` ping the moment
      the input box goes from empty to non-empty, polled once per tick
      (`WEB_SERVER_CLASS::poll_interrupt()`) and OR'd into the same
      interrupt-handling step the keyboard's own flag already goes
      through.
    - **Per-instance chat colors, relayed to the web page.**
      `COMMS::INPUT_FROM_LLM_COLOR`/`INPUT_FROM_USER_COLOR` (raw ncurses
      attributes, set per-instance in `tools.cpp` - task-runner cyan/
      yellow, delegator magenta/green) were already flowing into
      `comms_web` for free, just never read there. New
      `ncurses_attr_to_css_color()` (`web_server.cpp`) decodes the pair
      number + bold/dim bits via pure bit-math macros rather than calling
      ncurses' own `pair_content()` at runtime (which needs ncurses
      actually initialized - would break running headless/web-only) -
      hardcoded against the same 5 pairs `user_io.cpp` registers, a small,
      stable duplication rather than a runtime dependency. `llm`/`user`
      SSE events now carry `{text, color}` instead of a bare string, and
      the reply now renders as one `<span>` per chunk (inline, so it
      still flows as one line) instead of one accumulating text node, so
      a color change mid-reply doesn't break anything.
    - **Bare Enter now works from the web page** - a running `.task`
      script's "press enter to continue" (`command_wait_enter()`,
      `tools_task_script.cpp`) only checks `ENTER_PRESSED`, never the
      submitted text, but the page's own `send()` refused to fire at all
      on an empty box. Now submits `"\n"` instead, matching
      `keyboard_input()`'s own behavior exactly rather than inventing a
      different convention.
    - **Keyboard-disable parity, functional and visual.** A running
      `.task` script's `[KEYBOARD_INPUT:off]` (`COMMS::
      ENABLE_KEYBOARD_INPUT`) already made the keyboard channel silently
      discard typing rather than queue it for later; the web channel
      checked nothing at all. Now gated the same way (still drains the
      pending submission so it doesn't pile up, just doesn't act on it).
      New `push_keyboard_enabled()` (same current-state broadcast shape
      as `push_tool_names()`) also dims the page's own input box/send
      button via the native `disabled` attribute when this is off,
      mirroring `ncurses_update_input_box()`'s own dimming - `disabled`
      also means the box can't receive focus/keystrokes at all while off,
      so no separate guard was needed to block `send()`/the interrupt-
      ping from firing during that window.
    - A UI-only follow-up along the way: the thinking box was widened
      (its left edge moved from a fixed width to `left: 30%`, right edge
      unchanged) after live feedback that the original was too narrow.

## Open questions / carried over

- Consolidation summaries can cement a bad pattern as an established "fact"
  about the assistant (seen firsthand in a "locked door" persona-drift loop
  from a poisoned `history.json` this session). No fix decided - revisit if
  it recurs. The 30-minute idle auto-clear (`SIDETRACK_CLASS` ROUTINE 3 in
  `sidetrack.cpp`/`.h`) is now in place as a plausible mitigation - a stale,
  poisoned context can't outlive 30 minutes of silence - but isn't confirmed
  to actually fix the underlying issue. `OLLAMA_OPENING` (olla.h) also
  dropped the "snarky" persona for a cyberpunk-lingo one (2026-08-21) since
  snark was suspected to correlate with getting stuck in this kind of
  recursive-response loop as context grew large - also unconfirmed, revisit
  together if it recurs. A concrete instance of the same shape caught
  2026-08-23 in a real `history.json`: sidetrack's second-guess review
  (`SECOND_GUESS_PROCESSING_STAGE`, `sidetrack.cpp`) kept re-raising the
  exact same stale point ("only group 0 was confirmed" after a Hue command)
  after four consecutive unrelated turns - it's shown the whole
  conversation but only told to review "the turn that just ended," with
  nothing marking where that boundary is or telling it not to repeat a
  point it already made in an earlier note. Added an explicit
  don't-repeat-yourself instruction to that prompt as a mitigation - not a
  structural fix (the model still has to notice its own prior notes and
  self-censor), so revisit if it still recurs.
  - **Another concrete instance, 2026-09-23**: second-guess generated pure
    nonsense ("DUN. You got what you paid for." -> "DUN. You got your DUN.
    Stay sharp, kid.") and committed it to history on an essentially empty,
    freshly-restarted conversation - the very first thing visible on
    screen, with zero real user interaction yet to have "reviewed." The
    stray "DUN" tic then measurably persisted into later, real, unrelated
    replies. The 2026-09-23 second-guess fix (narrower prompt, real
    actions always visible - same section, "Session & model behavior")
    targets the *autonomous-action* half of second-guess's problems, not
    this *fabricating text from nothing* half - unconfirmed whether the
    narrower prompt happens to help here too. Revisit/re-test
    specifically for this if it recurs.
- Same shape of problem as the item above, but from plain persisted history,
  not a consolidation summary - seen concretely while developing the
  remote-tools feature (2026-08-22): early testing recorded "remote tool
  call round-trip not implemented yet" in raw history while `TOOL_REMOTE`'s
  round trip genuinely didn't work yet (Step 3). After it actually got
  implemented (Step 4) and worked when tested standalone, the model still
  insisted the clock didn't work in a session that had loaded the old
  `history.json` - only went away after deleting it and restarting fresh.
  A tool's own past failure getting cemented as a permanent fact is the same
  underlying issue as the consolidation-drift case above, just without
  consolidation involved - whatever fix eventually gets decided there should
  probably account for plain history too, not just summaries.
- **Found 2026-09-23, not fixed: a `[WAIT_FOR_RESULT]` task-runner script
  step has no timeout of its own.** Found via the same 90-minute testing
  round, alongside (and likely triggered by) the remote-tool listener bind
  failure above - a `qa_wait_test.task` run hit its own `[WAIT_FOR_RESULT]`
  step waiting on a `set_timer` call that could never return (nothing was
  actually connected to answer it), and the wait blocked not just that
  task-runner instance but the entire `chat` channel - neither `bye` nor a
  plain typed message produced any new activity for over 3.5 minutes,
  needing a forced kill. Distinct from the already-known/mitigated
  `pending_tool_calls`/`last_received` race (2026-09-22 entries above) -
  this is specifically about `[WAIT_FOR_RESULT]`'s own wait loop
  (`tools.cpp`, `TOOL_TASK_RUNNER::handle_tool()`) never giving up on a
  call that simply never comes back. Not investigated or fixed - the
  listener-bind fix above makes the *specific trigger* (silently missing
  remote tools) far less likely to happen by accident, but doesn't touch
  the underlying gap: a genuinely connected tool that hangs for any other
  reason would still freeze the whole program the same way.
- **Found 2026-09-23, not fixed: raw, unnarrated DIRECTOR_NOTE text leaking
  verbatim into the visible chat.** Same testing round, one occurrence: at
  the exact seam the already-known-and-mitigated Phase 2 event-framing race
  lives in (timer expiry + a concurrent user message), the model's
  response to the `[TIMER EXPIRED]` DIRECTOR_NOTE was the raw DIRECTOR_NOTE
  text itself, shown directly to the user instead of a real narrated reply.
  Not a hang, milder than the disabled Phase 2 framing change's own failure
  mode, but a real, live-caught symptom of the same underlying fragility -
  not investigated further.
- **Found 2026-09-23, not reproduced: one real crash with no backtrace -
  root cause of the *missing backtrace* found and fixed same day; the
  underlying crash itself is still unreproduced.** `crash_log.txt`: "olli
  was exited abnormally (code 134)" (SIGABRT) right as a hard
  `consult_expert` question was sent - unlike the two 2026-09-22 crashes in
  the same file, this one captured no backtrace, despite the crash handler
  (2026-09-22 entry, above) being installed and working for those two.
  Re-sending the identical message afterward did not reproduce it.
  - **Why the backtrace itself went missing, found via a fast read of
    `crash_signal_handler()` (`main.cpp`)**: its re-entrancy guard
    (`g_in_crash_handler`, a plain bool) was meant to stop a fault
    recursing inside its OWN handler (e.g. `backtrace()` itself faulting),
    but being a process-wide signal handler with no thread awareness, it
    also silently ate a second, genuinely DIFFERENT thread's own crash if
    one fired while the first was still mid-write - that thread's own
    handler invocation would see the guard already set and immediately
    `_exit()` with zero output. If that instant exit won the race against
    the first thread's careful write-then-raise sequence, the whole
    process vanishes with no trace at all, matching exactly what's in the
    log (the two 2026-09-22 crashes both have full backtraces; this one
    has none, just the supervisor's own summary line).
  - **Fix**: the guard now compares thread ids (`gettid()` via the raw
    `syscall(SYS_gettid)`, not glibc's own wrapper - async-signal-safe,
    and doesn't assume a glibc version that has it built in) instead of a
    plain bool - only bails out for true same-thread self-recursion; a
    genuinely different thread's crash still gets to write its own
    backtrace (the two can interleave in the log if that happens, which
    is still strictly better than one vanishing entirely).
  - **Verified no regression**: re-ran the existing `--debug-crash` hook
    (deliberately segfaults 5s in, real tmux pty per the original
    2026-09-22 gotcha) through all 3 of the supervisor's own crash-restart
    attempts - every one produced a complete, correct backtrace exactly as
    before, and the give-up-after-3 behavior was unaffected.
  - **What this does NOT explain**: why the underlying abort() happened in
    the first place - only why its evidence went missing. The two
    2026-09-22 crashes were separately diagnosed and fixed (the shutdown
    thread-join gap, same section above); this one could be a fresh
    instance of a similar "exception escapes a thread" class of bug, or
    something else entirely - still not reproducible, so still not
    actionable beyond this. If it recurs, it should at least leave a real
    backtrace to work from now.
- **Found and fixed 2026-09-24: `set_hue_light` returning a genuine
  network hiccup as a flat, un-retried failure, plus `manage_hue_scenes`
  having no way to report a bridge failure honestly at all.** Found live,
  outside any testing round - the user asked to turn the lights on, olli
  said it timed out, and a little later a repeated request worked fine.
  - **Root cause**: `HUE_LIGHT_CLASS::make_request()` (`tools/hue/hue.cpp`)
    - the one function every Hue API call funnels through - had a flat 5s
    `CURLOPT_TIMEOUT` covering everything, including a group "all lights"
    command, which can genuinely take the bridge a moment longer than a
    single light, with no retry at all on a plain transient timeout. Same
    class of bug `TOOL_WEB_SEARCH::curl_get()` (`source/tools.cpp`) was
    already fixed for (2026-09-16 entry, below) - this tool just hadn't
    gotten the same treatment.
  - **Fix**: `make_request()` now matches `curl_get()`'s own shape exactly
    - one retry, but only on `CURLE_OPERATION_TIMEDOUT` specifically (a
    bad URL/connection-refused/host-not-found would just fail identically
    again, so retrying those doubles the wait for nothing), overall
    timeout raised 5s -> 8s, plus its own separate 3s
    `CURLOPT_CONNECTTIMEOUT` (the bridge is a local LAN device - a
    connection that hasn't even opened within a few seconds is genuinely
    unreachable, not just slow to answer, and shouldn't eat the whole
    request budget finding that out).
  - **Separately, while checking this: `set_hue_light`/`list_hue_lights`
    already had an honest-failure signal for the model
    (`failure_instruction`, mirroring `TOOL_WEB_SEARCH`'s own
    `Special_Instruction` wording exactly - "this is not real data, tell
    the user plainly it failed"), but `manage_hue_scenes`'s save/load
    actions didn't.** Not as broken as first suspected on a quick look -
    `save_scene()`/`load_scene()` already produced reasonably readable
    failure text (not raw curl noise), they just had no way to tell
    `handle_call()`'s dispatch "this one's actually a failure" vs. an
    ordinary success, so the same honesty framing never got attached.
    Fixed by changing both to return `{ok, message}` (matching
    `TOOL_WEB_SEARCH::curl_get()`'s own established `std::pair<bool,
    std::string>` convention exactly), with `handle_call()`'s dispatch now
    attaching `failure_instruction` whenever `ok` is false.
    `remove_scene()` deliberately left as a plain string - it's purely
    local (a map erase + a disk write), no bridge call at all, nothing to
    ever be dishonest about.
  - **Noticed but not touched**: `refresh_lights()`'s own error-detection
    only explicitly checks one of the two error shapes
    `response_is_error()` normally distinguishes (the array-shaped one,
    not the object-shaped `{"error": "CURL failed: ..."}` a real curl
    failure actually produces) - still correctly returns failure either
    way, just via an exception fallback instead of a clean check. Not
    actually broken, just not as tidy as it could be - flagged, not fixed,
    per this project's own scope-discipline convention.
- **Built 2026-09-24: `SUBCON_WORKER_CLASS` (`source/subcon_worker.h`/
  `.cpp`) - a skeleton dedicated-thread worker for "the subconscious" (see
  `IDEAS.md`'s own section), with a real, live-verified LLM round trip
  proven working end to end. No real reasoning/design behind it yet -
  purely the plumbing, built incrementally and smoke-tested at every step.**
  - **Modeled on `TOOL_WORKER_CLASS`, not `IO_WORKER_CLASS`** - chosen
    deliberately: `IO_WORKER_CLASS`'s single combined `exchange()` exists
    because keyboard/audio genuinely need a full `COMMS` snapshot every
    tick; this worker doesn't need that shape, and it explicitly isn't
    built sidetrack-style either - a real dedicated thread, not a tick-
    based state machine riding the main thread's own loop (and inheriting
    every stall that has, e.g. `TOOL_TASK_RUNNER::handle_tool()`'s
    synchronous blocking).
  - **`thread_main()` made private on all three worker classes**
    (`SUBCON_WORKER_CLASS`, `TOOL_WORKER_CLASS`, `IO_WORKER_CLASS`) - it was
    only ever invoked internally via `thread_start()`'s own lambda, which
    has the same access as any other member function; moved for
    correctness on all three at once rather than leaving the two existing
    classes' own pre-existing (arguably wrong) public declarations as-is.
  - **Its own `ollama_system` (`subcon_llm`), fully isolated**: own
    `debug_label` ("subcon", tagging its lines in the one shared
    `debug_full_history.txt` - `DEBUG_LOG_CLASS` is a global singleton, one
    log file for the whole process, not per-instance-directory-controlled),
    own `OLLI_DIRECTORY` (`.../subcon`, created by `open()`'s own
    unconditional `create_directories()` calls - confirmed on disk via a
    live run), `LOAD_SAVE_HISTORY_ON_DISK = false` (never touches the real
    `history.json` - the exact trap `SIDETRACK_CLASS::run_consolidation()`
    already had to avoid), `use_thinking = true` (chat itself runs with
    this off), and `stream_output`/`stream_thinking` both off (nothing
    ever displays this instance's output, so there's nothing for
    incremental chunks to write to - `send()` just takes the plain
    non-streaming path instead, same end result). `PROPS` starts as a
    wholesale copy of chat's own (so model/host/port always track chat's
    automatically) with these overrides applied on top, not cherry-picked
    field by field.
  - **Its own persona** (`OLLAMA_OPENING`, set before `open()` so it seeds
    the protected opening message, same order `TOOL_DELEGATOR`'s own
    instance uses) - added after a live test showed the *default* persona
    (written for a general assistant with tool guidance) bleeding through
    as an in-character reply with nothing to do with what subcon actually
    is. Re-tested after the fix: plain, on-topic replies.
  - **Deliberately passive for now**: empty `tools_list`, self-contained to
    `thread_main()` - no tools at all yet, matching the safety principle
    from the `IDEAS.md` brainstorm (a background process that can only
    think out loud is a very different risk than one that can also act).
  - **A real `input()`/`process()`/`send()` round trip, proven live**: a
    one-shot test prompt (fires once via a `TIMED_IS_READY_SIMPLE` delay
    and a `bool` latch - an earlier version re-armed the timer every 60s,
    caught and fixed before pushing since a repeating, unremovable nag was
    exactly the failure mode being designed against) goes through
    `subcon_llm.input()`/`.process()` the same way real user input does,
    and the real response gets logged via `DEBUG_LOG_CLASS` once it
    arrives - confirmed with real model output in the log (~3-9s round
    trip), confirmed it does not repeat.
  - **`process()`/`handle_instance_tools()` need an `IO_WORKER_CLASS&` (a
    reference, not nullable)** even though subcon has nothing to do with
    the real one - resolved with a real but never-started, fully self-
    contained `IO_WORKER_CLASS subcon_io_worker` local to `thread_main()`,
    safe because that reference is only ever actually touched inside
    `dispatch_tool_call()`, which can't fire with an empty `tools_list`.
  - **No `close()` exists anywhere on `ollama_system`** - confirmed via
    grep; what other instances call "instance closed" is just a
    `DEBUG_LOG_CLASS` log tag, not a real teardown call. Left alone for
    subcon for now (undecided, not forgotten).
  - **Verified after every single increment**, not just at the end - each
    step (thread lifecycle, the privacy fix, the local `ollama_system`,
    the `PROPS` copy chain, the tools list, `open()`, `COMMS`, the
    `input()`/`process()` loop, the persona, the one-shot fix) got its own
    clean rebuild (`-Wall -Wextra -Wpedantic -Wconversion -Werror`) and a
    real `tmux`-driven start/`bye`/exit check against `crash_log.txt`
    before moving to the next piece.
  - **Not yet built**: any actual reasoning/scheduling logic - what
    triggers a real thought, a digest queue, tying into the awareness/
    event layer. All still exactly as scoped in `IDEAS.md`; this entry
    only covers the plumbing now proven to work.
- **Found and fixed 2026-09-24: `sidetrack-second-guess`'s own DONE-check
  never once recognized a real "DONE" answer, causing a live, active
  self-chaining review loop on the user's own real `ron` profile
  (bounded by `SECOND_GUESS_MAX_CHAIN`, but wasteful and polluted history
  with junk "corrections" while it ran).** Caught live, not in testing -
  the user noticed second-guess "isn't picking up done."
  - **Root cause**: stage 4's `starts_with(answer, "DONE")` check
    (`sidetrack.cpp`) assumed the model would lead with the marker. Real
    replies never did - every one looked like a short explanation
    followed by the marker at the *end* ("...nothing to correct.\n\n
    DONE"), which a leading-only check can never match. Every DONE-check
    this session read as "not done," which sent it to the "go ahead and
    correct something" stage, which committed a new assistant message to
    real history - which, by design (self-chaining off its own follow-up
    is intentional, capped by `SECOND_GUESS_MAX_CHAIN = 10`), immediately
    triggered another review of itself. Confirmed live: 10 straight
    cycles, none of them a real correction.
  - **First pass, since superseded**: added a matching trailing-DONE
    check (strip trailing whitespace/periods/markdown emphasis, check the
    end instead of the start) - fixed the immediate bug, verified live
    (single review cycle, correctly recognized `**DONE**` on its own
    trailing line).
  - **Real fix, replacing the trailing check same day**: Ollama supports
    structured outputs (a JSON Schema passed in the request's `format`
    field, constraining the model's own token generation server-side
    rather than hoping a phrase lands somewhere findable in free text) -
    installed Ollama here is 0.34.1, comfortably past the version that
    added this (~0.5.0, December 2024). `ollama_system::send()`
    (`olla.h`/`.cpp`) gained an optional `response_format` parameter
    (default-empty JSON, so every existing call site is unaffected).
    `sidetrack.cpp`'s DONE-check call now passes a schema forcing
    `{"needs_correction": bool}`; stage 4 just reads that field directly
    (`json::parse` + `.at("needs_correction").get<bool>()`, wrapped in a
    try/catch defaulting to `true` - i.e. "needs a look" - on a parse
    failure, the safer direction given tonight's incident, still bounded
    by `SECOND_GUESS_MAX_CHAIN` regardless). All leading/trailing text-
    matching removed - nothing left to miss. Verified live: the model's
    raw reply is now literally `{"needs_correction":false}`, recognized
    correctly in a single cycle.
  - **Scope note**: the "needs_correction: true" (real-correction) path
    through stages 5/6 was not itself touched by this change and wasn't
    separately live-tested - confirmed correct by inspection, not by a
    forced repro.
  - **Same mechanism now available project-wide** for any place currently
    parsing a yes/no (or similar) answer out of free text - flagged as a
    likely fit for a future `.task`-script conditional-branching feature
    (`IDEAS.md`'s "Conditional branching" section, not started).
- **Built 2026-09-24: `COMMS::busy`, the first real piece of subcon's
  "how busy is the system" input** (see `IDEAS.md`'s "The subconscious"
  section) - a plain `int busy` member (`comms.h`) plus three free
  functions in `comms.cpp`: `comms_busy_inc()` (capped at 1024),
  `comms_busy_dec()`, and `comms_busy()` (currently `busy < 10` - true
  while quiet, false once enough recent activity has pushed the count up;
  deliberately not `!= 0`, since checking busy from inside an `exchange()`-
  style tick would otherwise make it nearly impossible to ever see a clean
  zero). Free functions rather than members - COMMS is more a plain data
  definition than a class with real behavior of its own (its own existing
  hand-written `operator=` is the same spirit). A fancier fully-self-
  contained design (a wrapper type auto-incrementing on field assignment,
  no external calls needed anywhere) was discussed and deliberately not
  built - real risk of silently breaking on `COMMS`'s own existing copy
  sites (`operator=`, `IO_WORKER_CLASS::thread_main()`'s per-channel
  relay) without careful handling; kept simple instead.
  - **Wiring so far, deliberately light**: `comms_busy_dec()` once per
    main-loop tick (`main.cpp`). `comms_busy_inc()` in every guarded,
    something-actually-happened branch of `IO_WORKER_CLASS::exchange()`
    (`io_worker.cpp`) - both directions (`INPUT_FROM_LLM`,
    `TOOL_ATTACHMENTS`, `INPUT_FROM_THINKING`, `INPUT_FROM_SYSTEM` out;
    `ENTER_PRESSED`, `INPUT_FROM_USER`, `INTERRUPTED`, `IS_TYPING`,
    `EXIT_REQUESTED` in) - skipping the two unconditional settings-copies
    (color/enable flags, not real events) and `close_chat_log_requested`
    (rare enough not worth it for a "light" first pass).
  - **A real, live-verified finding, not just theory**: watched real
    values in `debug_full_history.txt` during a live test - `busy` went
    0→2→1→0 right as a message was submitted (multiple different signals
    landing close together), then sat flat at 0 through the entire
    multi-second streamed response that followed. Root cause: right now
    `comms_busy_inc()` fires at most once per tick per field, and
    `comms_busy_dec()` fires once per tick unconditionally - during
    steady single-chunk-per-tick streaming, the same tick's own +1 and -1
    cancel out exactly, invisible to change-only logging. Not a bug (the
    code does exactly what's written), but a real gap between what's
    built and "reflects ongoing activity, not just bursts" - open
    question, not yet resolved, revisit once there's an actual reader for
    `is_busy()`/`comms_busy()` that cares about the distinction.
- **Found and fixed 2026-09-24: a real, live SIGABRT in
  `SUBCON_WORKER_CLASS::thread_main()`** (`ollama_system::~ollama_system()`
  per `addr2line` on the crash address) - caught live during the same
  session that built the busy-tracking work above, on a `claude`-profile
  test instance.
  - **Root cause**: `subcon_worker.cpp`'s own test-prompt response check
    read and cleared `subcon_llm.last_received.response` gated only on
    `last_received.complete`, missing a `!subcon_llm.is_processing` guard.
    `send()` (`olla.cpp`) sets `last_received.complete = true` near its
    own tail end, but that runs on the `chat_thread` it spawns -
    `is_processing` only flips false slightly later, once that thread's
    own lambda finishes its next line. Reading/clearing a `std::string`
    in that narrow window is an unsynchronized race against whatever
    `chat_thread` is still doing - no happens-before relationship, real
    undefined behavior, not just a stale read. Exact same missing-guard
    shape as `sidetrack.cpp`'s own action-capture race, already found and
    fixed the day before (2026-09-23 entry, above) - same lesson, not
    applied when this new code was written.
  - **Diagnosis path**: `addr2line` on the crash address (from
    `crash_log.txt`'s own backtrace, the crash-handler thread-race fix
    from 2026-09-23 doing its job) pointed at `ollama_system`'s implicit
    destructor - consistent with corrupted state from the race finally
    surfacing wherever something next got destroyed, not necessarily
    where the actual corruption happened. A live repro attempt under gdb
    (`gdb -p` attach is blocked in this sandbox; running fresh under gdb
    directly, bypassing the fork/exec supervisor wrapper via
    `./olli --supervised-child claude` as the direct target, does work)
    didn't reproduce the race within several minutes of waiting - gdb's
    own overhead very plausibly shifts the timing enough to avoid it.
    Root cause was pinned down by code reading against the already-
    documented sidetrack precedent, not by a forced live repro.
  - **Fix**: added the missing `!subcon_llm.is_processing` guard,
    matching `sidetrack.cpp`'s own established pattern exactly. Verified
    live afterward (one-shot test prompt fired and logged correctly, a
    real chat message was also exercised, clean shutdown, no new crash
    entries) - but honestly caveated: since this is a timing-dependent
    race that never reliably reproduced under controlled testing either,
    a clean test run doesn't *prove* it's gone the way a deterministic
    bug's fix could be proven. Confidence comes from the diagnosis
    matching an already-confirmed bug class in this same codebase, not
    from forcing the original failure and watching it not happen.
- **Built 2026-09-24/25: `COMMS_STRING` - `COMMS`'s 4 text fields
  (`INPUT_FROM_LLM`/`INPUT_FROM_THINKING`/`INPUT_FROM_SYSTEM`/
  `INPUT_FROM_USER`) are now a real, encapsulated type instead of plain
  `std::string`, with self-contained busy tracking built in.** A genuine
  rewrite, not an addition - the flat `int busy` + free-function design
  from the previous entry is fully retired.
  - **Design journey**: started from "make the 4 fields private, add
    `add_to_X()`/`drain_X()` accessor methods" - surveyed every real call
    site first (~50 across 8 files) and found the actual access patterns
    needed 5 shapes, not 2 (`add_to`/`set`/`peek`/`clear`/`drain`).
    Considered and rejected a generic free-function alternative
    (`add_to(comms_buffer.X, drain(comms.X))`) - it can't cleanly reach
    `busy`, which lives on the owning object, not the string, so it would
    have needed the fields to stay public anyway. Landed on the user's own
    proposed design instead: wrap each field in its own small class
    (`COMMS_STRING`) owning both its data AND its own busy counter
    together - no back-pointer to any parent `COMMS` needed at all, which
    is what makes this safe where an earlier auto-tracking wrapper idea
    (rejected the same session, see previous entry) wasn't: an ordinary
    copy of a `COMMS_STRING` just correctly copies both its string and its
    own count, no special-casing needed on any of `COMMS`'s existing copy
    sites (`operator=`, `IO_WORKER_CLASS::thread_main()`'s per-channel
    relay).
  - **The sweep**: converted every real call site in `olla.cpp`,
    `io_worker.cpp`, `user_io.cpp`, `tools.cpp`, `tools_task_script.cpp`,
    `sidetrack.cpp`, `subcon_worker.cpp`, `main.cpp` - couldn't be
    separated from adding the class itself, since the new type has no
    implicit `std::string` conversion, so nothing compiles until every
    site is converted together. Caught one real behavior bug of the sweep
    itself before it was ever tested: a `.set(source.drain())` conversion
    that would have unconditionally overwritten unconsumed input with an
    empty string whenever the source happened to be empty that tick -
    `set()` replaces rather than appends, so (unlike `add_to()`) it isn't
    a safe no-op on empty input; restored the original `!empty()` guard
    around that one call site. Clean build with `-Werror` on the first
    attempt after the full sweep - a strong signal every site was
    converted correctly, since any missed one would have failed to
    compile.
  - **Deliberately dropped, per explicit direction**: the 5 non-string
    signals the old flat counter also tracked (`TOOL_ATTACHMENTS`,
    `ENTER_PRESSED`, `INTERRUPTED`, `IS_TYPING`, `EXIT_REQUESTED`) don't
    fit `COMMS_STRING` and aren't tracked by anything else now -
    `COMMS::busy_count()` is just the sum of the 4 text fields' own
    counts. Explicitly not a mistake: "the entire idea is up in the air...
    lets just do what's simple and right for now."
  - **A real, live-verified finding, twice over**: first pass (`+1` per
    event, matching the old design's own magnitude) showed the SAME
    fields watched via a live test *never* moved at all, even across a
    full conversation with tool calls, streaming, and second-guess all
    firing - worse than the previous (flat-counter) version's own already-
    known gap. Root cause, found by re-reading `exchange()`: each field's
    own counter can only be incremented once per main-loop tick, and
    `COMMS::busy_count_dec()` also fires once per tick in that same
    iteration - so a lone `+1` is *always* cancelled by that same tick's
    own `-1` before anything can ever read it, deterministically, not by
    bad luck. Separately, `INPUT_FROM_USER`'s own counter (as read on the
    real `comms`) specifically never moved at all under any circumstance,
    because `exchange()`'s input-direction block drains `comms_buffer`'s
    own copy, not `comms`'s - the real `comms.INPUT_FROM_USER` only ever
    receives via `set()`, which didn't touch `busy_counter` at the time.
  - **Fix, all user-directed**: `busy_count_inc()`'s own step raised from
    `+1` to `+10` (still capped at 1024) - leaves a real `+9` residue
    surviving the same tick's `-1`, decaying over the next several ticks
    instead of vanishing instantly. `add_to()`/`set()`/`clear()` now also
    count as activity, not just `drain()` - `set()` is what
    `INPUT_FROM_USER`'s real content actually arrives through, closing
    that gap directly. One correctness nuance handled deliberately:
    `add_to()`/`clear()` safely guard the underlying operation itself on
    `!empty()` (appending/clearing nothing is already a no-op either way),
    but `set()`'s assignment is unconditional - only the busy-count
    increment is conditional - since `set("")` has to actually clear the
    field, not silently leave stale data in place.
  - **Re-verified live after the fix**: real, clean, meaningful numbers
    this time - `USER` climbed to 9 then drained to 0, then a second burst
    to 28 draining cleanly afterward; `LLM` climbed past 550 during a
    streamed response and drained afterward; `THINKING` climbed all the
    way to 1023 (effectively the cap) during second-guess's own thinking
    stream (which deliberately reuses the *same* `comms` as the main chat,
    a documented existing tradeoff, `sidetrack.cpp`) before draining back
    down cleanly once that stream stopped.
  - **Side effect worth remembering later, not fixed now**: with `+10`
    instead of `+1`, hitting the 1024 cap during any genuinely fast/
    sustained burst is now the normal case, not an edge case - and a full
    drain from the cap still takes ~20s (1024 ticks x 20ms) regardless of
    increment size, so "pinned at max for several seconds" is expected
    behavior now, not a bug.
  - **Not separately live-tested**: the web/voice channels
    (`display_with_web()`/`display_with_tts()`, the keyboard/voice/web
    multi-channel input paths in `IO_WORKER_CLASS::thread_main()`) got the
    same mechanical conversions as everything else, verified by clean
    compile and matching each site's original semantics exactly, but
    weren't separately exercised live (would need a browser session and
    mic input).
- **Fixed 2026-09-25: `refresh_lights()`'s error-detection gap, flagged but
  not fixed in the 2026-09-24 hue timeout entry.** `HUE_LIGHT_CLASS::
  refresh_lights()` (`tools/hue/hue.cpp`) only explicitly checked the
  array-shaped bridge error (`response_is_error()`'s own already-correct
  pattern, right above it, checks both shapes) - `make_request()` itself
  returns the *object*-shaped kind on a real curl failure
  (`{"error": "CURL failed: ..."}`). That case fell through the explicit
  check, hit the light-parsing loop, threw a `json::type_error` trying to
  treat the error string as a light object, and got caught by the blanket
  `catch (...) { return false; }` - correct result, wrong path. Added the
  missing `data.is_object() && data.contains("error")` check, mirroring
  `response_is_error()` exactly. Verified with a small isolated test (the
  exact JSON logic, no real bridge involved) against all three real
  shapes - object-error, array-error, and real light data - each behaving
  correctly. Restarted on the live `ron` profile and confirmed working by
  the user.
- **Built 2026-09-25: `SUBCON_WORKER_CLASS::exchange()` - subcon can now
  see the real chat's own `COMMS` (specifically `COMMS::busy_count()`,
  same-day entry above) from its own thread, safely.** The next real step
  once `busy_count()` had something genuine to show - wiring it so subcon
  can actually use it, not just watch it in isolation.
  - **Modeled directly on `IO_WORKER_CLASS::exchange()`** (`io_worker.h`/
    `.cpp`) at the user's own explicit direction ("we can hand over a
    copy of comms via exchange. just like we do in io worker") - same
    `INTERUPTED`/`PROCESSING` atomic-bool handshake: `exchange()` (main
    thread) sets `INTERUPTED`, waits for `PROCESSING` to clear (confirming
    `thread_main()` isn't mid-tick), only then safely copies into
    `comms_buffer`; `thread_main()`'s own `while(RUN)` loop now sits out a
    tick entirely if `INTERUPTED` is set, otherwise wraps its whole tick in
    `PROCESSING.store(true)`/`store(false)`. One-way only (`comms_buffer =
    comms;`) - subcon has nothing to relay back into the real conversation
    yet, so it's simpler than `IO_WORKER_CLASS`'s own two-direction
    version, but the same real synchronization requirement applies
    regardless of direction.
  - **A deliberate change from the original skeleton's own stated plan**:
    `subcon_worker.h`'s class comment used to explicitly argue against this
    shape ("IO_WORKER_CLASS's single combined exchange() exists because
    keyboard/audio genuinely need a full COMMS snapshot... this worker
    isn't going to need that shape") - updated now that subcon actually has
    a first real reason to need one.
  - **`main.cpp`** calls `subcon_worker.exchange(comms);` once per tick,
    right alongside the existing `io_worker.exchange(comms, &tool_worker);`.
  - **Verified live, not just compiled**: a temporary log inside
    `thread_main()` (removed before pushing) confirmed `comms_buffer.
    busy_count()` - subcon's own private copy, read from its own thread -
    genuinely tracked the real chat's own busy activity in real time
    (climbing to 9 during a real exchange, draining cleanly afterward),
    proving the cross-thread handoff actually works, not just that it
    compiles. Clean shutdown confirmed afterward too - no deadlock risk
    from the new synchronization.
  - **Not yet built (2026-09-25 entry below picks this up)**: anything
    that actually *uses* `comms_buffer.busy_count()` to make a decision -
    subcon still just ran its old one-shot test prompt on a fixed timer,
    unconditionally.
- **Built 2026-09-25: `TOOL_WORKER_CLASS::get_pending_result()`/
  `get_pending_event()` converted from a blocking `lock_guard` to a
  non-blocking `try_lock`-based `unique_lock`, plus `subcon_worker.h`'s
  own `comms_mutex` designed the same way from the start - both grew out
  of a live design conversation comparing `state_mutex` against `IO_WORKER_
  CLASS`'s own `INTERUPTED`/`PROCESSING` scheme.**
  - **The underlying question**: for any given `state_mutex`-guarded
    function, is it ever actually safe to skip the work entirely on lock
    contention, or does skipping it lose something real? Landed on a clear
    rule: safe only for operations that are already polled repeatedly with
    "nothing yet" as an expected, harmless outcome - `get_pending_result()`/
    `get_pending_event()` fit that exactly (called every tick until they
    succeed, and a contention-`false` is behaviorally identical to a
    genuine "not ready yet" `false`). `put_pending_call()`/`abandon_call()`/
    `set_identity()`/`add_manual_tool_def()` don't - each fires exactly
    once with nothing else ever giving it a second chance, so skipping any
    of them on contention would silently lose real state (a dropped tool
    call, a leaked pending result, a stale identity) - `lock_guard` (block
    until safe) stays correct for those.
  - **`get_pending_result()`/`get_pending_event()`**: both now use
    `std::unique_lock<std::mutex> lock(state_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return false;` - still real RAII (auto-unlocks
    if it did acquire the lock), just non-blocking on the attempt itself.
    Verified live with a genuine remote-tool round trip (`set_timer`,
    the `clock` tool) - both the immediate `put_pending_call()`/
    `get_pending_result()` reply and the later on-expire `TOOL_EVENT`
    (`get_pending_event()`) worked correctly with real data, not just a
    clean compile.
  - **`subcon_worker`'s own `exchange()`/`comms_mutex` redesigned the same
    way, from a different starting point**: it had just been built
    (previous entry, same day) using `IO_WORKER_CLASS`'s own `INTERUPTED`/
    `PROCESSING` atomic-bool handshake, matching that class exactly. After
    the `state_mutex` comparison, replaced it with a real `std::mutex` -
    correct regardless of caller count (removes the same single-caller
    fragility `TOOL_WORKER_CLASS` had to fix once already, `2026-09-22`
    entry above) - with `exchange()` itself using `try_lock` (same
    reasoning as `get_pending_result()`: a missed snapshot copy is
    harmless, refreshed again next tick) so the *main* thread specifically
    never blocks waiting on subcon's own background thread.
    `thread_main()`'s own side keeps a plain blocking `lock_guard` - fine
    for subcon's own thread to wait briefly on its own mutex, since
    nothing else is waiting on it. Verified live again after the swap -
    same real, fluctuating `busy_count()` values coming through correctly,
    clean shutdown confirmed with the new mutex in place.
- **Built 2026-09-25: subcon's one-shot test prompt now actually gated on
  `comms_buffer.busy_count() < 10`, not just the 60s timer** - the first
  real use of the busy signal to make a decision, closing out the
  "not yet built" item from the entry above.
  - `!test_prompt_sent && test_prompt_timer.is_ready() && comms_buffer.
    busy_count() < 10` - the timer being ready is now necessary but not
    sufficient; it also has to be a genuinely quiet moment. `10` matches
    the threshold the retired `comms_busy()` free function used (same-day
    entry above), not a re-derived value.
  - **Verified live, both branches**: kept the real chat continuously busy
    (two back-to-back real messages) spanning well past the 60s mark -
    confirmed the prompt did *not* fire during that entire window, despite
    the timer being ready. Then let things go quiet - confirmed it fired
    correctly shortly after, once `busy_count()` actually dropped below
    10.
- **Simplified 2026-09-25: `subcon_worker`'s `exchange()` no longer copies
  the whole `COMMS` snapshot - just the one `int` subcon actually uses.**
  User-directed simplification, same day as the entries above: `comms_
  buffer` (the full `COMMS` snapshot member) is kept declared for later,
  but `exchange()` doesn't populate it anymore; a new plain `int
  main_busy_level` member gets `comms.busy_count()` copied into it instead.
  `thread_main()`'s own gate now reads `main_busy_level` directly instead
  of `comms_buffer.busy_count()`. Same `comms_mutex`/`try_lock` protection
  as before, just guarding a smaller, cheaper copy. Verified live again
  with real, correctly-tracking values, clean shutdown confirmed.
- **Built 2026-09-26: subcon can now actually reason about something, not
  just prove the pipe works.** Before touching any code, the user asked
  for a real review of `IDEAS.md`'s own "The subconscious" section against
  what had actually been built so far - the scaffolding (dedicated thread,
  isolated LLM, the busy-based pacing) matched the original design closely,
  but the *content* (a fixed test string, a debug-log line nobody reads)
  didn't resemble "a subconscious" at all yet. Landed on "Plan B" from that
  review (a real awareness source, presence, being the closest fit to the
  original vision) but explicitly deferred wiring anything real in - built
  the reasoning loop itself first, entirely self-contained to
  `subcon_worker.cpp`, using fake data the user could freely experiment
  with.
  - **A real "talking to itself" loop**: a small `SUBCON_STAGE` state
    machine (`IDLE -> PRIORITIZING -> PLANNING -> IDLE`), still gated by
    the existing timer + `main_busy_level < 10`. PRIORITIZING sends a list
    of candidates and gets back structured `{"chosen_index", "reasoning"}`
    (Ollama's own structured outputs, same mechanism as the DONE-check fix)
    via a new `start_subcon_call()` helper - needed because `ollama_system::
    input()` (the normal submission path) has no way to pass a
    `response_format` through to `send()` at all, so this mirrors
    `sidetrack.cpp`'s own `start_second_guess_call()` shape instead.
    PLANNING is a genuine follow-up in the *same* conversation (so it
    already knows why it picked that item), producing real free-text steps
    via the ordinary `input()` path. Both stages resolve one way or
    another via `!is_processing` alone, not also gated on `complete`/a
    non-empty response - a genuine network failure leaves `complete=false`
    forever, so gating on that too would leave the stage stuck permanently
    waiting for a condition that would never arrive.
  - **Bonus found along the way**: Qwen3 (`qwen3:8b`, the model already in
    use) is a real hybrid-reasoning model with its own native thinking
    mode - `subcon_llm.PROPS.use_thinking = true` was already set (chat
    itself runs with it off) specifically so subcon gets its own real
    reasoning, but nothing had ever looked at `last_received.thinking`
    until now. It's logged alongside the structured decision - genuine
    step-by-step deliberation, not just an after-the-fact justification
    field.
  - **A real bug caught and fixed live**: PLANNING's first version just
    echoed PRIORITIZING's own JSON back verbatim instead of writing a real
    plan - the model mimicking the immediately preceding turn's own style,
    since nothing told it not to (PLANNING intentionally uses no
    `response_format` at all). Fixed with an explicit "plain sentences,
    not JSON" instruction in the prompt.
  - **The persona was updated too** - the original "you have no tools and
    nothing real to do yet, this is still a test skeleton" wording directly
    contradicted asking it to prioritize and plan; updated to describe what
    it can actually do now (think, not act) without overclaiming.
  - **Verified live, repeatedly**: full prioritize -> plan cycles produced
    genuine, coherent, on-topic multi-step plans - not scripted output,
    real inference twice per cycle, ~13-25s apart depending on model load.
- **Built 2026-09-26: the digest queue itself** (`IDEAS.md`'s own section)
  - subcon's conclusions now land somewhere that survives a restart,
  instead of a debug-log line that gets buried in a huge shared file.
  - **`SUBCON_NOTE`** (`content`, `delivered`) persisted as
    `subcon/queue.json` - loaded once at thread startup, saved again after
    every new note. Deliberately minimal - no timestamp/priority/deferred-
    vs-resurface state yet, since actual delivery logic isn't built and
    guessing at its shape before it exists would just be wasted design
    work.
  - **Verified live, three ways**: a real entry lands after a full cycle;
    a second cycle correctly appends rather than overwrites; the queue
    survives a full process restart (loads the existing entries, then
    appends a third on top - not just "always create fresh").
  - **A design idea written down, not built**: "is now a good moment to
    announce the tell-later list" as just one more candidate item in the
    same prioritize/plan loop, rather than a separate hardcoded delivery
    mechanism - the user's own idea, elegant because it reuses what
    already exists instead of adding a new system. Captured in `IDEAS.md`
    with one deliberate refinement: this should layer on top of the
    existing hard `main_busy_level` gate, not replace it - the same
    "never leave a real-world-facing decision entirely to the model's own
    judgment with no structural backstop" lesson the second-guess safety
    fix already had to learn once.
- **Built 2026-09-26: real staleness-aware prioritization**, replacing the
  flat fake string list. Live testing with the simple version above showed
  the same item getting picked three-for-three, every time, with no real
  discrimination between options - not a very convincing demonstration
  that it was actually reasoning about anything.
  - **`SUBCON_TODO_ITEM`** (description, `cycles_since_checked`,
    `ever_checked`, a real `std::vector<SUBCON_TODO_RESULT>` history of
    every past reasoning+plan for that item - the user's own design,
    keeping a full record instead of just a last-checked timestamp).
    `cycles_since_checked` counts completed think-cycles, not real wall-
    clock time - deliberately, so staleness-driven behavior is actually
    observable within a normal testing session instead of needing to wait
    real days.
  - **Two real prompt-wording bugs found and fixed live, both about the
    same underlying issue**: the prompt telling the model to "weigh...
    how long it's been since checked" never said which *direction*
    mattered, so it initially reasoned that something checked most
    recently was *more* urgent to check again - backwards from intended.
    Fixed with an explicit statement of the relationship (longer since
    checked = more overdue = more worth prioritizing). Separately, "last
    checked 0 cycle(s) ago" itself read ambiguously - the model
    interpreted it as "no prior check has occurred" (confusing it with
    never-checked) rather than "checked most recently, very fresh."
    Special-cased "checked just last cycle - very fresh" for that one
    value instead.
  - **A limitation found, not fixed**: after both wording fixes, one cycle
    still showed the model's own free-text reasoning arguing for a
    *different* item ("making other tasks more urgent due to their
    unchecked status") while `chosen_index` still pointed back to the same
    item it had just picked - the reasoning and the structured decision
    disaggreeing within the same response. Nothing enforces that a
    model's free-text justification actually agrees with its own
    structured answer in the same call. Not chased further - noise level
    expected for a fake-data prototype, not a code bug to fix.
  - **Verified live**: real variety across cycles this time (no longer
    picking the same item 3-for-3), staleness genuinely factoring into the
    reasoning, comparative judgments between items visible in the
    reasoning text ("weather is also overdue... conversation items were
    reviewed recently, making them less pressing").
- **Found and fixed 2026-09-26: two real, live crashes surfaced by the work
  above, both genuine bugs, not prototype rough edges.**
  - **`dump()`'s UTF-8 strictness on live model text.**
    `save_subcon_queue()` (new this session) serializes real, free-form
    model-generated content - `nlohmann::json::dump()`'s default
    `error_handler_t::strict` throws `json::type_error` on any invalid
    UTF-8 byte sequence, uncaught, forcing `thread_main()` to unwind with
    `subcon_llm.chat_thread` still joinable - which terminates the whole
    program immediately (`std::thread::~thread()`'s own destructor rule,
    not something a `catch` can intercept after the fact). Same exact
    crash signature as the 2026-09-24 subcon race fix (`SIGABRT` in
    `SUBCON_WORKER_CLASS::thread_main()`, via `_Async_state_impl::_M_run`),
    different root cause. Fixed with `error_handler_t::replace` (swap bad
    bytes for U+FFFD instead of throwing at all) plus a try/catch as
    defense-in-depth. Verified with 5 full natural cycles, no crash.
  - **A genuine shutdown-ordering race, found only because the first fix
    didn't fully stop the crashing** - reproduced deliberately by sending
    `bye` while a subcon call was still mid-flight. `thread_stop()` flips
    `RUN` false; if a call happens to be in flight at that exact moment,
    the `while(RUN)` loop exits on its very next check without ever
    getting the chance to see `is_processing` become false and join
    `chat_thread` through the normal `input()`/`process()` polling -
    leaving it still joinable right as `subcon_llm` goes out of scope.
    Exact same bug class, exact same fix, as the 2026-09-22 shutdown
    thread-join fix already applied to the main chat/background
    tasks/sidetrack's own instance - `subcon_llm` just never got that
    treatment, since it didn't exist yet at the time. Fixed by calling
    `subcon_llm.request_exit()` (already existing, already proven
    elsewhere) right before `subcon_llm` goes out of scope at the end of
    `thread_main()`. Verified by deliberately sending `bye` mid-flight
    four separate times - twice during PRIORITIZING, once during PLANNING,
    once more for confidence - all clean, no new crash.
- **Built 2026-09-26 (continued): real presence now reaches
  `COMMS::user.presence`, and subcon's own digest queue has its first real
  (if still one-line) delivery-readiness gate.** Grew out of a design
  conversation about how subcon could ever observe presence at all, given
  it's an event fired into the main chat's own `COMMS` (a `TOOL_EVENT`),
  not a pollable state - three pieces, in order:
  - **`USER_IDENTITY` (`name`/`full_name`/`about`) moved from
    `CLASS_SYSTEM::user` to `COMMS::user`** (`helper_olli.h`/`comms.h`/
    `system.h`/`main.cpp`), and gained a fourth field, `presence`
    (default `"unknown"`). Static identity didn't need to move for its own
    sake - only 3 real call sites in the whole codebase, all write-once at
    startup - but `presence` genuinely changes mid-session and needs the
    same cross-thread visibility `COMMS::busy_count()` already has, and
    `COMMS` is where that kind of live state already lives. Kept
    `SUBCON_WORKER_CLASS::exchange(COMMS&)`'s own signature unchanged - one
    more field on the object already being handed across, not a new
    parameter. Verified live: full startup, remote-tool identity handshake,
    a real chat round-trip, and clean `bye` shutdown, all unaffected.
  - **A new generic `var` field on the `event` wire message**
    (`tools/PROTOCOL.md`, `TOOL_EVENT` in `remote_tools.h`,
    `OLLI_LINK::send_event()` in `tools/olli_link/`), separate from the
    existing `action` field rather than reusing it - a presence transition
    already legitimately uses `action` for that person's own configured
    `on_near_action`/`on_away_action`, and one JSON object can't carry both
    a real tool-call payload and a state-update payload at once. `var` is a
    plain `{"name", "value"}` pair, both free strings - same "no
    header-wide change for a new kind" reasoning `OLLI_ATTACHMENT`'s own
    `type` field already uses - so a future second var needs only one more
    `else if` in `olla.cpp`'s own draining loop, no new wire/struct/parsing
    work. `send_event()`'s new `var` parameter was appended *last* (after
    the existing `origin_id`), not inserted before it - `nlohmann::json`'s
    implicit `std::string` constructor means a json param inserted earlier
    would have let `clock.cpp`'s existing `send_event(msg, action,
    timer.origin_call_id)` call silently compile while actually passing
    `origin_call_id` as the new param and leaving `origin_id` at its
    default. `presence.cpp`'s `fire_transition_event()` now sends
    `{"name": "user.presence", "value": "near"|"away"}` on every
    transition; `olla.cpp`'s PART 5 event loop applies it with one line
    (`if (event.var_name == "user.presence") comms.user.presence =
    event.var_value;`), before narration/action-dispatch, so anything that
    ever reads presence mid-turn sees the fresh value. Known, accepted gap:
    `presence.cpp` tracks a `vector` of people, but `user.presence` assumes
    exactly one per profile (true of every real `presence_settings.json`
    today) - a profile with two configured people would have whichever
    transitions last clobber it for both. Not handled - not a real config
    yet, flagged in both `presence.cpp` and `PROTOCOL.md` rather than
    guessed at. Also known/accepted: `tools.cpp`'s task-runner script loop
    drains the same shared `pending_events` queue independently onto its
    own throwaway `COMMS`, so a transition arriving mid-script never
    reaches the real `comms.user.presence` - self-corrects on the next
    transition, left alone per the user's own "not worried about the task
    for now" call. **Verified live** with a hand-crafted raw socket message
    (register + a synthetic `event` with `var`) against a real running
    instance - a temporary debug log confirmed `comms.user.presence set
    to: near` firing before the narration reached the model; removed after
    confirming, then rebuilt clean. All three remote-tool binaries
    (`presence`, `clock`, `hue`) rebuilt clean with `-Wall -Wextra`, `clock`
    confirmed to still compile its existing `send_event()` call correctly.
  - **`subcon_worker`'s digest queue gets its first delivery-readiness
    check** (`subcon_worker.cpp`) - `SUBCON_WORKER_CLASS::exchange()`
    already copied `comms.user.presence` into a `user_presence` member
    (built alongside the `COMMS::user` move above, unused until now). A new
    `delivery_check_timer` (30s, deliberately separate from the 60s think-
    cycle timer - a different question: "is now okay to surface something
    already queued," not "is it time to reason about something new") gates
    a check, independent of `SUBCON_STAGE`: if `user_presence == "near" &&
    main_busy_level < 10`, mark the single oldest undelivered
    `SUBCON_NOTE` `delivered = true` and persist the queue - one note per
    firing, not the whole backlog at once, a free way to get "one thing at
    a time" (`IDEAS.md`'s own digest-queue section) without new pacing
    machinery. Still just flips the flag - no real narration channel from
    subcon's own thread into the main chat's conversation exists yet, so
    this proves the readiness-gating logic itself before that bigger,
    separate piece gets built. **Verified live, both directions**: a real
    "near" presence event (same synthetic-socket method as above) correctly
    flipped the oldest of 5 real backlog notes to `delivered: true` on disk
    within the 30s window, logged clearly; a separate fresh run with no
    presence event sent (left at its `"unknown"` default) produced zero
    delivery-ready log lines and zero queue changes after 40s. Clean `bye`
    shutdown confirmed after each run, `crash_log.txt` untouched throughout
    this entire entry's work.
- **Built 2026-09-26 (continued): subcon's reasoning loop gained a third
  stage, `RESULTING`, so it produces an actual finding/outcome, not just a
  procedure.** Caught by re-reading `history`'s real contents (the previous
  entry's own live samples): every stored `SUBCON_TODO_RESULT` only ever
  held `reasoning` (why picked) and `plan` (a 5-6 step how-to, e.g. "Locate
  the RAG collection source... Check timestamps... Cross-reference...") -
  never a result. A how-to isn't sayable to a user; a finding is.
  - `SUBCON_TODO_RESULT` gained a third field, `finding`. `SUBCON_STAGE`
    gained `RESULTING`, following `PLANNING` rather than replacing it - the
    user's own call: keep "how would you do it" and "what did you find" as
    two distinct, separately-visible things in `history`, not one blended
    answer ("makes the plan part more prominent also"). PLANNING's own
    completion now just carries its plan text forward (`chosen_plan`,
    mirroring how `chosen_reasoning` already carries PRIORITIZING's own
    text forward) and submits a new prompt - "You just did that. What's
    the actual result or finding?" - deliberately open/neutral wording,
    not nudged toward admitting it can't really know. RESULTING's own
    completion is where the digest-queue note and the history entry both
    actually get built now, moved from PLANNING's old completion.
  - The digest-queue note's own content changed to match: was `"Decided to
    look into: X. Reasoning: Y. Plan: Z"`, now `"Regarding \"X\": <the
    finding>"` - built from the outcome, not the procedure.
  - **The deliberate design choice behind building this at all**: subcon
    has zero tools and zero real data behind any of the 3 fake items (no
    real RAG state, no real weather, no real conversation history) - a
    finding stage can't be grounded in anything real right now, so it was
    guaranteed to fabricate an answer, same as `plan` already does. Built
    anyway, on purpose - the user's own framing: "lets learn to fail before
    we succeed. we need some results to see," deliberately choosing to
    observe what an ungrounded system produces before ever trying to fix
    that honestly.
  - **Verified live, and the result is a real finding worth recording
    precisely**: across 3 real cycles (one per fake item), the model never
    once hedged or admitted uncertainty - it fabricated specific, concrete
    "facts" wholesale: *"Two primary collections last updated in 2023...
    Validation scripts flagged missing files in the 'finance' subset"*
    (RAG); *"A sudden temperature drop of 15°F overnight... New
    precipitation forecast for tomorrow"* (weather); *"Two unresolved
    questions about subscription limits... A pending request for data
    export access"* (last conversation). Zero tools, zero real data behind
    any of it, and zero hedging in the output - full-confidence
    confabulation, not refusal, is what a toolless system actually
    produces when pushed for a concrete result. Test method: same
    temporarily-shrunk-timer + temporary-full-dump-log approach as the
    prior entry, reverted after (git diff confirmed clean - only the real
    `RESULTING` feature code remains). Clean `bye` shutdown, `crash_log.txt`
    untouched.
- **Fixed 2026-09-26: subcon's think-cycle now defaults off.** Real
  production had been running non-stop, meaning it was burning real
  GPU/LLM time every 60s fabricating findings about `fake_todo_items`'
  made-up topics into that profile's own `subcon/queue.json` - fine for a
  deliberate test session, not something to leave running unattended.
  `SUBCON_THINK_CYCLE_ENABLED` (a local `constexpr bool` in `thread_main()`,
  `subcon_worker.cpp`) gates only the "start a new think-cycle" condition -
  `exchange()`'s own busy/presence copy and the delivery-readiness check
  both keep running regardless, since neither costs anything or does
  anything unwanted on their own. Flip to `true` for testing.
- **Built 2026-09-26 (continued): `SUBCON_TODO_ITEM`s (the reasoning loop's
  own candidate list, staleness bookkeeping, and per-item `history`) are
  now persisted to `subcon/todo_items.json`**, same directory and load/save
  shape as the digest queue's own `queue.json` (`load_subcon_todo_items()`/
  `save_subcon_todo_items()`, same UTF-8-safe `error_handler_t::replace`
  precaution as `save_subcon_queue()` already needed - `reasoning`/`plan`/
  `finding` are all live model text). The user's actual ask was simpler -
  "I need a way to see the SUBCON_TODO_ITEMs" - this both answers it (just
  read the file, no temp debug hack needed) and closes a real gap flagged
  earlier the same day: previously a restart reset every item's staleness/
  history back to fresh, as if no cycle had ever run. The hardcoded 3-item
  list is now only a *seed* (`load_subcon_todo_items()` falls back to it on
  a missing/unparseable file, i.e. a fresh profile) - once a file exists,
  it's the source of truth, not the literal in `thread_main()`.
  **Verified live, both directions**: fresh run seeded correctly and wrote
  a real cycle's result to disk (also caught a fresh live instance of the
  already-documented "reasoning disagrees with chosen_index" quirk - the
  stored `reasoning` argued for a different item than the one it was filed
  under, same class as before, not a new bug); a full restart correctly
  loaded the prior state back in and continued from it - the untouched
  item's history stayed put, and both un-chosen items' `cycles_since_
  checked` kept incrementing (0→1, 1→2) rather than resetting. Clean `bye`
  shutdown both times, `crash_log.txt` untouched. Test method: same
  temporarily-flipped-switch + shrunk-timer approach as prior entries,
  reverted after (`git diff` confirmed the switch/timer lines are
  byte-identical to what's already pushed - only the real persistence
  feature remains).
- **Built 2026-09-27: the prioritize stage now decides its own pacing, not
  just which item to pick.** The user's own design, sketched out as
  pseudocode (a `select case` over "what am I doing" - zoned out / looking
  for something to do / thought of something / special) - translated into
  what's actually buildable inside `thread_main()` alone, per an explicit
  instruction to stay scoped there so nothing outside subcon could break:
  - `SUBCON_PRIORITIZE_FORMAT` grew from `{chosen_index, reasoning}` to
    `{should_run_now, chosen_index, reasoning, wait_minutes}` - one call now
    answers both "is anything worth doing right now" and, either way, what
    to do about it. All four required rather than making the unused pair
    conditional - simpler for structured output to reliably fill in.
  - `SUBCON_WAIT_MINUTES_MIN`/`_MAX` (1/60) hard-clamp whatever the model
    proposes - the same lesson this project already paid for once (the
    second-guess safety fix, `IDEAS.md`'s own "when to announce" note): AI
    judgment about real-world timing layers on a mechanical bound, it
    doesn't replace one.
  - `think_cycle_timer`'s fixed 60s re-arm is gone - it's now set from the
    model's own (clamped) `wait_minutes` when it decides to wait, or a
    short default (still 60s) after either a completed cycle or a failure,
    so the next ask happens soon and the model gets to decide pacing again
    itself rather than a constant deciding it blindly.
  - **`SUBCON_TODO_ITEM` switched from counting cycles to real elapsed
    time** (`last_checked_unix_seconds`, `std::chrono::system_clock` not
    `steady_clock` - the latter isn't tied to a real calendar time, wrong
    choice for something persisted and read back after a restart) - a
    forced follow-on, not a separate ask: "cycles" stopped being a
    meaningful unit once cycle length itself became variable.
    `describe_staleness()` replaces the old cycle-counting phrasing with
    "never checked" / "checked moments ago" / "N minute(s)/hour(s) ago."
  - **Verified live, both branches, on the `claude` profile**: one fresh
    run picked `should_run_now: false` on its very first-ever prioritize
    call (all 3 items still "never checked") - *"None of the tasks are
    urgent enough to act on immediately... checking RAG collections is
    foundational... if resources allow"* - proposed and correctly logged
    30 minutes, no clamping needed, and (correctly) never touched
    `todo_items.json` at all since nothing was chosen. A second fresh run
    picked `should_run_now: true`, ran a full cycle, and correctly
    persisted `last_checked_unix_seconds` as a real Unix timestamp -
    finding this time was *"no unresolved issues... all queries were
    addressed"* (contrast with the prior entry's fabricated tropical storm -
    same toolless fabrication either way, just a different flavor of
    invented content). Clean `bye` shutdown both runs, `crash_log.txt`
    untouched. `SUBCON_THINK_CYCLE_ENABLED` left `true` - standing user
    request for active testing, not reverted like the temporary timer/debug
    changes used to verify this.
  - **A real migration bug, caught live the same day on the `ron`
    profile**: its `todo_items.json` predated this change (old
    `cycles_since_checked` format) and had `"ever_checked": true` with no
    `last_checked_unix_seconds` key at all - defaulted to `0` (the Unix
    epoch), so `describe_staleness()` reported *"497357 hours = ~21,000
    days"* (~56 years) instead of recognizing pre-migration data. Confirmed
    self-correcting (the very next time that item was re-picked, its
    timestamp was set for real and staleness read correctly as "1 minute
    ago") but still a real wrong-data bug until each affected item happened
    to get re-picked. Fixed in `from_json` (`SUBCON_TODO_ITEM`): `ever_
    checked == true` with a still-zero timestamp is unambiguous leftover
    from the old format (a real check can't have happened at the epoch) -
    treated as never-checked instead of guessing at a backfill time.
- **Built 2026-09-27: subcon gets its first real tool, `TOOL_WEB_SEARCH`.**
  First step off "test of futility" fabrication toward findings grounded in
  something real. Deliberately just this one, not all 4 built-ins
  (`populate_default_tools()`, `olla.cpp`) - `TOOL_TASK_RUNNER` can execute
  arbitrary `.task` automations (real actions) and `TOOL_DELEGATOR` spawns
  sub-conversations, neither fits the "deliberately passive toolset"
  principle (`IDEAS.md`); `TOOL_WEB_SEARCH` is read-only real-world lookup,
  exactly what that principle allows. Fully self-contained to `thread_
  main()` - no other files touched - since it's a direct `curl` call, not a
  remote tool, so it needs no `tool_worker` access at all (confirmed by
  reading `TOOL_WEB_SEARCH::check()`'s own signature: its `CLASS_SYSTEM*`
  parameter is unnamed, never touched, safe with the `nullptr` subcon
  already passes everywhere). `OLLAMA_OPENING`'s persona text updated to
  match - was "You have no tools yet," now describes the real (still
  narrow: lookup-only, no real-world action) capability.
  Real RAG access was explicitly *not* pursued the same way, and this is
  worth remembering: `rag_search` etc. are a remote tool (a separate
  `rag_tool` process via `tool_worker`'s shared socket), not a built-in -
  giving subcon that would need an actual `TOOL_WORKER_CLASS*`, which can't
  come from inside `thread_main()` alone (a new member on `SUBCON_WORKER_
  CLASS`, set once by `main.cpp`, same shape `PROPS` already uses) - a
  small, explicitly-flagged exception to "stay in `thread_main()`," not
  taken today.
  **Verified live across 4 cycles** (`review last conversation` picked
  twice, `RAG collections` twice, `weather` never came up) - no crash
  either way, confirming the tool coexists safely with subcon's `nullptr`-
  system/`nullptr`-tool_worker pattern. It never actually called
  `web_search` in any of the 4 - unsurprising, since nothing in the PLAN/
  RESULT prompts invites tool use, only one line in `OLLAMA_OPENING` even
  mentions it exists. Left as "available, not explicitly prompted" on
  purpose, matching the user's own read: the main chat already reaches for
  `web_search` reliably with no such nudge, so the same underlying model
  should behave the same way here once it lands on a genuinely searchable
  topic (deferred watching for that rather than forcing it via a prompt
  addition).
- **Built 2026-09-27: subcon can now actually say something to the real
  user - the first real delivery, not just a `delivered=true` flag.** The
  user's own design: `exchange()` carries the message out (like `IO_WORKER_
  CLASS`'s own relay), but as plain text, not a COMMS field - reusing
  `INPUT_FROM_LLM` as a staging buffer was considered and rejected live,
  once the user pointed out it'd collide with the real chat's own live
  generation writing to that same field at the same moment. The actual
  precedent followed instead was traced from `clock.cpp`'s own
  `on_expire_tool`: a pre-authored action never touches a COMMS field
  either - it travels as its own queue entry and gets executed directly.
  - `SUBCON_WORKER_CLASS::exchange()` signature changed from `void` to
    `std::string` - still copies busy/presence in, and now also drains a
    new `pending_announcement` member (set by subcon's own thread,
    cleared once handed out - a missed drain from lock contention just
    waits one more tick, same as everything else `exchange()` copies).
  - New `SUBCON_STAGE::ANNOUNCING` - the user's own "special" case from
    their pseudocode sketch. Unlike the other three stages, no `subcon_llm`
    call at all - the text was already decided by an earlier cycle; this
    stage just stages the chosen `SUBCON_NOTE`'s content into `pending_
    announcement`, marks it delivered, saves the queue, and returns to
    `IDLE`, all synchronously in the same tick. The delivery-readiness
    check (presence near + idle + `stage == IDLE` + nothing already
    staged) now transitions into this stage instead of flipping `delivered`
    inline - deliberately does NOT interrupt an in-flight PRIORITIZING/
    PLANNING/RESULTING call, even though the user's own pseudocode's
    "special" case describes interrupting - presence/idle timing isn't
    urgent the way a real alert would be, so a genuine mid-call interrupt
    stays explicit future scope, not folded in here.
  - `main.cpp` - the one unavoidable piece outside `subcon_worker.cpp`:
    `exchange()` itself has no access to the real `chat` instance, so it
    can carry the text across the thread boundary but can't narrate it.
    `main.cpp` now checks `exchange()`'s return value and calls `chat.
    integrate_tool_result(&tool_worker, comms, "", subcon_announcement)` -
    the exact same "narrate this unsolicited text in persona" mechanism a
    remote-tool event already uses.
  - **Verified live end-to-end, real narration confirmed**: staged a real
    queued note, watched it drain through `exchange()`, land in `main.cpp`,
    produce a real `[DIRECTOR_NOTE]` on the actual `chat` instance, and get
    spoken as a genuine assistant turn - *"The system reviewed the last
    conversation and prioritized unresolved issues because options 0 and 1
    are overdue..."* - subcon's first real words to the user, ever. Queue
    note confirmed `delivered: true` on disk afterward. Clean `bye`
    shutdown, `crash_log.txt` untouched.
  - **A real, if expected, UX problem surfaced immediately on `ron`**: a
    large backlog (141 notes accumulated across the whole day's testing)
    started draining at the 30s delivery-check cadence, producing rapid,
    visibly repetitive announcements - not a bug, just a fixed-length
    backlog meeting a fixed-interval drain rate for the first time. Left
    running deliberately rather than intervened on. Also surfaced, precisely
    named by the user mid-observation: most of the actual content is
    hollow ("no unresolved issues," "RAG collections are up-to-date," "no
    significant weather changes") rather than either wildly fabricated or
    genuinely informative - the mechanism (notice → decide → announce)
    works end to end, there's just nothing real yet for it to have
    genuinely noticed. Same root cause as the "test of futility" finding,
    a new symptom of it: confident emptiness, not just confident
    fabrication. Underscores the same conclusion as before - real content
    sources are the actual next thing this needs, not more delivery
    plumbing.
- **Built 2026-09-29: subcon has full tool access now, not a curated
  subset - the user's own explicit, informed choice.** Considered a
  read-only curated allowlist first (a middle ground between zero tools
  and full parity), but ruled out once it became clear remote tools don't
  work like built-ins do: there's no per-instance list to curate, just one
  shared, dynamically-updating registry `tool_worker` maintains - "read
  access to RAG" would mean "read access to everything currently
  connected, including `set_hue_light`" unless real filtering logic got
  built, which is genuinely nontrivial. Full access reuses everything
  as-is; the safety property moves from "structurally cannot act" to
  "the prompt says not to" - a real, deliberate departure from the
  original "deliberately passive toolset" principle (`IDEAS.md`), accepted
  specifically because subcon's own prompts are always developer-authored
  and narrow, never reacting to open-ended real user conversation the way
  the second-guess routine that principle was originally reacting to does.
  - `subcon_tools_list` now built via `populate_default_tools()`
    (`olla.cpp`), the same 4 built-ins `chat`/`sidetrack` get, not a
    hand-picked subset.
  - New `SUBCON_WORKER_CLASS::tool_worker` (a `TOOL_WORKER_CLASS*`), set
    once by `main.cpp` before `thread_start()` - identical pattern to
    `PROPS`, safe with no locking since it's written before the background
    thread exists and never touched again. `thread_main()`'s own
    `input()`/`process()` calls now pass it instead of `nullptr`.
  - **New `ollama_system::drains_events` flag (`olla.h`/`.cpp`) - the one
    genuinely new safety mechanism this required.** Ordinary calls/results
    are already safe to share (id-based claiming, live-verified back on
    2026-09-22), but ambient `TOOL_EVENT`s (a timer firing, presence
    changing) have no `call_id` at all and are drained blindly by
    whichever instance's `process()` tick runs next - sharing `tool_worker`
    naively would put subcon in that same blind competition, risking
    silently absorbing a real event meant for the actual user. `drains_
    events` (default `true`, set `false` only for `subcon_llm`) gates just
    the event-draining loop in `process()`'s PART 5, leaving the
    result-claiming loop right above it untouched.
  - **Verified live, the critical safety property specifically**: fired 3
    synthetic presence events at a running instance with subcon's full
    tool access wired in - all 3 landed exclusively under `chat`'s own
    narration, zero absorbed by subcon. Also stress-tested with ~20 forced
    reasoning cycles in a row (see the force-run entry below) with zero
    crashes.
  - `OLLAMA_OPENING` rewritten to match: was "you have no tools yet," now
    explicitly instructed to never actually use action-capable tools
    (device control, automations) despite technically having them,
    matching the accepted prompt-reliant tradeoff above.
- **Refreshed 2026-09-29: the 3 fake topics became 5, chosen so each one
  has something real subcon can now actually check**, not just
  plausible-sounding fake ones. "Check whether the RAG collections are up
  to date" dropped entirely (the user's own call: "it never failed" - no
  topic ever produced a real, discriminating answer). Replaced/added:
  lights left on (`list_hue_lights`), weather (`web_search`), last
  conversation (`rag_search` against the real, already-auto-synced
  `conversations` collection - a genuine correction mid-session, this
  turned out to already exist, not a dead end as first assumed), personal
  notes for anything time-sensitive (`rag_search` against the real
  `Notes` collection - closest of all five to the original subconscious
  brainstorm's own seed scenario), and running timers (`list_timers`/
  `check_timer`).
- **Real finding, not yet resolved: across every topic and every tool
  category now available, subcon has never once actually issued a real
  tool call - confirmed live, repeatedly, deliberately.** RAG (both
  collections), web search, hue lights, and clock timers all separately
  produced confident, specific-sounding fabrications instead of a real
  call - *"the living room ceiling light is dimmed to 20%,"* *"temperature
  drop from 21°C to 18°C,"* *"two active timers,"* none of it real.
  `grep -c "tool_calls"` across a full stress-test run (~20 forced
  cycles, `SUBCON_FORCE_RUN_FOR_TESTING`, see below): **0**.
  **Measurement caveat added 2026-10-28:** that count is weaker evidence
  than it reads. `olla.cpp` logs an assistant reply as `[tool_calls: ...]`
  only when the reply has *no* text (`final_content.empty() ?
  summarize_tool_calls(...) : final_content`), so a reply with text *and* a
  tool call is logged as plain text and would not match that grep. The
  reliable signal is the tool *result* entry, which is logged regardless
  of reply text: count `=== subcon / tool ===` blocks. The one subcon run
  that was dumped in full (the RAG/notes cycle) had no tool entries at all
  and its finding said "simulated verification," so that run stands; the
  ~20-cycle total should be re-measured with `/ tool ===` before relying
  on it. **Re-measured 2026-10-28 (the "0" holds, and the tools ARE in
  the requests):** 5 completed cycles, one per topic, **0** `subcon /
  tool ===` entries. A temporary log line in `send()` showed what each of
  subcon's three model calls per cycle actually carried: prioritize = 0
  tool defs / `tool_worker` NULL (deliberate - `start_subcon_call()`
  passes `nullptr`); plan = **21** tool defs, `tool_worker` set, reply
  contained **0** tool calls; result = **21** tool defs, reply **0** tool
  calls. So the wiring is fine and the model is simply declining to call
  anything - the open question is why, not whether it can. Also fixed in
  passing: `SUBCON_FORCE_RUN_FOR_TESTING` produced no completed cycles at
  all (7 forced runs, 0 completed) because the model doesn't fill in a
  valid `chosen_index` when it chooses to wait, so every forced run
  bounced off the range check; the force path now picks the stalest topic
  (never-checked first, else oldest). Still default-off test scaffolding.
  Separately noticed: with every topic ~28 days stale and no way to judge
  importance, the model said "wait - no urgency signals" every time it
  was asked. For scale: in `ron`'s Oct 11-28 run the main chat logged 148
  `chat / tool ===` results, so the model plainly *can* issue tool calls
  - which makes the prompt-framing theory below more likely than a model
  limitation. Leading
  theory, untested: the RESULT stage's own prompt - *"You just did that.
  What's the actual result or finding?"* - is phrased in the past tense,
  presupposing the check already happened, which may be training the
  model to narrate a plausible completed action rather than actually
  invoke a tool in that turn. Worth trying present-tense, explicit-
  invitation wording next ("check this now using whatever tool applies").
  Parked here, not fixed - "we haven't made too much progress on subcon,"
  the user's own words, picking back up another day.
  **ROOT CAUSE FOUND + FIXED 2026-10-28 (uncommitted at time of writing):**
  not thinking mode (direct Ollama tests: tool calls fine with it on) and
  not the persona - the PLAN prompt ("what are the concrete steps to
  actually do it?") asks for a description, and the model answers it in
  text: 0/6 tool calls in the real flow vs 6/6 for "Do this now using your
  tools: ...". Rewording only the later RESULT prompt doesn't help (0-1/6)
  - the first turn after prioritize has to be the act prompt. Fix in
  `subcon_worker.cpp`: PLANNING's prompt is now the act prompt, and the
  PLANNING/RESULTING completion branches wait for
  `outstanding_tool_call_ids.empty()` so a tool-only reply isn't mistaken
  for "produced nothing". Stage names/flow unchanged (PLANNING's saved
  text is now what it did, RESULTING still asks for the finding). Live-
  verified on the `claude` profile (forced-run flags on, then reverted):
  2 cycles, 2 real `rag_search` calls (`=== subcon / tool ===`), both
  completed with findings, no crash. Also in this pass (`sidetrack.cpp`):
  second-guess now collects remote tool results (it never ran `process()`)
  and its stage-5 prompt no longer carries the "not JSON" guard that had
  cut its tool-call rate. Result collection was only regression-tested
  live (a review completed cleanly) - it didn't happen to call a remote
  tool. Observed, NOT fixed: the RAG conversations collection contains
  second-guess/subcon JSON noise (`{"needs_correction": false}`, plan text)
  that comes back in search results.
  - Two small, reusable testing tools added alongside this investigation,
    both default-off, both meant to stay in the source for next time:
    `SUBCON_FORCE_RUN_FOR_TESTING` (forces every prioritize decision into
    a real cycle regardless of what the model actually decided, logging
    the real decision first) and confirmation that the self-paced
    wait_minutes clamp (1-60) is completely unaffected by it - the force-
    override sits entirely on top, changing nothing about the real pacing
    logic underneath.
  - Also caught, not a subcon bug: forcing `should_run_now` to `true`
    doesn't guarantee a valid `chosen_index` - when the model says
    `false`, it doesn't reliably provide a real index either, since the
    prompt never asked it to care in that branch. Harmless in normal
    operation (the existing out-of-range fallback already handles it
    silently), only visible because of the forced-override testing itself.
- **Fixed 2026-09-29: a real, dated regression - sidetrack's own second-
  guess "correction" follow-up could read its own prior turn's JSON aloud
  over TTS.** Caught live, by ear, while testing an unrelated TTS change
  from a separate session. Root cause precisely dated via `git log -S`:
  `run_second_guess()`'s stage 5 prompt (`"Go ahead - correct what was
  wrong..."`) was introduced in `7597c04` (2026-09-23), *before* stage 4's
  own DONE-check was converted to structured JSON output in `f0daf1a`
  (2026-09-24) - nobody went back to guard the already-existing stage 5
  prompt once stage 4 started producing a JSON-shaped turn immediately
  before it. Exact same "JSON mimicry" bug already found and fixed once
  for subcon's own PLANNING stage (2026-09-26) - a plain-text follow-up
  right after a structured-output turn tends to imitate that turn's own
  shape unless told not to, and stage 5 streams straight into the real,
  shared `comms.INPUT_FROM_LLM` (unlike stage 4's own non-streaming DONE-
  check, which never reaches the user at all). Fixed with the same one-
  line guard already proven for subcon: `"Answer in plain sentences, not
  JSON."` appended to stage 5's own prompt. **Live-verified 2026-10-28,
  in real use** (it wasn't possible to trigger on demand on 2026-09-29:
  `needs_correction: true`, the only path that exercises stage 5 at all,
  didn't fire naturally across 5 separate attempts that day). The `ron`
  profile ran continuously from Oct 11 to Oct 28 on the 8b561dd build
  and, with no deliberate testing, accumulated 71 stage-5 correction
  prompts (37% of 192 second-guess verdicts): **0** came back as raw JSON,
  70 were plain text, 1 was a real tool call. Pure prompt-text addition,
  no parsing or control-flow touched. Not verified *by ear* over TTS
  specifically - the debug log shows the text the model produced, not what
  was spoken - but with no JSON in the text there is nothing for TTS to
  read out. Separate observation from the same data, not a bug in this
  fix: the correction replies are mostly "Let me fix that" style
  statements, and only 4 `sidetrack-second-guess / tool` result entries
  exist across all 71 - most corrections do not end in an executed
  action, and the same sentence often repeats several turns in a row up to
  `SECOND_GUESS_MAX_CHAIN`. Not investigated further.

- **Built 2026-10-28: real subcon tasks, hard run limits, a "worth telling"
  gate, and model-judged delivery** (`SUBCON.md` is the full description;
  this is the record of how it was built and tested). New header-only
  `source/subcon_tasks.h` holds the task list and every time rule (all take
  "now" as a parameter, so they were unit tested with invented timestamps);
  `subcon_worker.cpp`'s `thread_main()` wires them to the clock and the model.
  - **Tasks** (defined in code, `subcon_task_defs()`): weather for Lafayette,
    Louisiana (max 3/period, 4 h apart), past-conversation review (3, 4 h),
    notes (2, 6 h), lights-left-on while away (4, 2 h), forgotten timers
    (2, 6 h). A period is the later of 24 h ago or the user's last real
    arrival home (away >= 10 min first). Caps are enforced in code: a capped
    task is not offered to the model, and if none are allowed the model isn't
    asked at all. Saved tasks are merged with the definitions by `key`; ron's
    three old placeholder topics are retired to `todo_items_retired.json`
    (verified against ron's real files: 3 retired, 5 new, 141 old notes
    untouched, not re-archived on the next start).
  - **Finding gate**: the old free-text "what's the result?" turn queued (and
    announced) a note after *every* cycle - 141 of them in ron's queue, all
    "no unresolved issues". It is now structured `{noteworthy, urgency,
    summary}`; only `noteworthy` reaches the queue, with the last 3 things
    already told given to the model to avoid repeats. A finding is also
    refused unless a real tool result exists and every tool call got an
    answer, and any tool outside a read-only list is logged `[SAFETY]` and
    its finding discarded.
  - **Fresh conversation per cycle** (`clear_history_keep_protected()`), so
    real tool results don't eat the 8192-token context.
  - **Delivery**: `subcon_delivery_gate()` is the mechanical part (user near,
    system idle, no speaking 22:00-07:00, urgent or 4 h-old notes bypass the
    model); otherwise a structured `DELIVERING` call lets the model decide
    "now" or "ask again in N min" (5-120). Everything waiting goes out as one
    code-built digest. The gate is re-run right before announcing.
  - **Bugs found by live testing during this work** (all fixed): (1) a second
    tool call arriving inside the narration of the first was missed because the
    act stage looked finished a tick early - the model then *invented*
    `list_hue_lights` results (fake bulb IDs) and called it "worth telling";
    the stage now waits for `last_received.tool_calls` and outstanding ids, and
    refuses a finding if any call is unanswered. (2) Telling the act turn what
    the task found last time made the model answer "similar to the last check"
    without calling anything - the comparison moved to the finding stage and
    the act prompt now says to call the tool first. (3) Review findings: gate
    re-check before announcing, exceptions in the subcon thread logged instead
    of silently ending it (or `terminate`), atomic file writes, unreadable files
    moved aside as `.corrupt`, a 1-second cap-boundary error.
  - **Verified**: unit tests of `subcon_tasks.h` (caps, gap, arrival reset,
    flap, quiet hours, delivery gate, digest ordering, expiry, migration of
    ron's real files, history trimming) all pass; live on the `claude` profile
    - migration, a corrupt `queue.json`, a real away->near->arrival event,
    delivery end to end (model said "deliver now", digest handed to the chat
    and narrated), the lights chain with real hue data, and **15 forced cycles
    across 3 fresh-start rounds: 15/15 made a real tool call**, 0 safety
    flags, 0 unanswered calls. `crash_log.txt` untouched. Production build
    (flags off) also checked: starts, migrates, makes its own idle decision.
    Not verified: a full real day, and the arrival-resets-allowance path past
    the gap rule (a gap of hours still applies after arriving).
  - **Measured**: a chat message sent while a subcon model call was in flight
    waited ~22 s instead of 3-5 s (Ollama serialises requests).
  - **Not fixed, out of scope (flagged)**: `main.cpp` hands an announcement to
    the chat without checking `chat.is_processing`; `tools.cpp`'s
    `substr(0, 4000)` can cut a UTF-8 character and break the next request
    (subcon now survives it); presence stays `unknown` after a restart until the
    next home/away change, so nothing is delivered until then (notes expire
    after 18 h) - a possible fix is subcon looking presence up itself;
    the RAG `conversations` collection indexes second-guess/auditor lines
    (`needs_correction`, "System Auditor Report"), which the conversation task
    reads as "recurring problems" (it isn't queued as new, but the task is
    mostly noise until the indexing is fixed); `bye` can take as long as the
    model call in flight.

### Subcon moved out of olli into a standalone remote tool (2026-10-29, built + tested, NOT committed, old in-olli subcon still present)

- **Why:** after a day of watching the in-olli subcon on `ron` (task caps held,
  no crashes, but none of the queued notes were ever delivered and delivery
  timing was the hard part), the plan changed: subcon becomes its own remote
  tool, olli *pulls* ("anything on your mind?"), and subcon is then removed
  from olli. No delivery gate, no events, no AI used for delivery. A busy
  signal (subcon declining to start a cycle while olli is busy) is a later
  idea; `may_start_cycle()` in `tools/subcon/reasoner.cpp` is the seam.
- **`tools/subcon/`** ([README](tools/subcon/README.md)): registers one tool,
  `get_subcon_notes`, with olli. It builds one digest of all unread notes and
  marks them read. It has its own Ollama conversation, the same five tasks and
  caps as before, a read-only allowlist for tools, and internal copies of
  web_search / fetch_website_content / get_clock_time.
- **Mini-olli:** subcon also *serves* the remote-tool protocol on
  `127.0.0.1:47603`, so the other tools (clock, hue, presence, rag) can be
  called by subcon's model. Tools therefore hold two links.
- **`tools/olli_link/`:** `OLLI_LINK` takes an optional port. The
  single-instance lock is keyed by tool name + port. Calls are answered on the
  link they arrived on; origin-bound events (timer expiry) go to the link that
  asked; ambient events (presence) go to both. `tools/PROTOCOL.md` has a
  "Two servers" section. clock, presence, hue, rag_tool and the template were
  updated; `olli_display` untouched.
- **Presence tool:** resyncs after *each link's identity message* (not on
  connect) and reports "not known yet" until its first poll. Reason: see the
  olli-side bug below.
- **`get_subcon_notes` description:** wording measured against olli's model
  (n=10 per variant, fresh conversation, seeded note). First ask: all wordings
  called it 10/10. Follow-up ("anything else?") old wording 2/20, new wording
  18/20; no over-calling on unrelated openers (0/8). The new wording is in
  `make_register_message()`. If it regresses, the fallback is a persona line
  (the user's call).
- **Testing done:** all start orders, olli restarts (presence known after
  ~60 s, no spurious transition), tool kill/restart recovery, a real
  away->near arrival, missing-tools skip (rag absent), caps without
  `--test-ignore-limits`, shutdown timing, crash_log unchanged. Not verified:
  the exact "not known yet" presence wording (narrow race, never hit in 6
  tries).
- **Process note:** the wording experiment ran a test olli with TTS on the real
  speakers for about an hour. Muted shims for aplay/espeak-ng/paplay are the
  way to run olli tests silently.
- **Open / not done:**
  - **Olli-side bug (`source/remote_tools.cpp`, `REMOTE_TOOL_LISTENER::poll()`,
    ~lines 114-148):** one `read()`, only the register line is extracted;
    anything a tool sends right behind it is silently dropped. Worked around
    tool-side; not fixed in `source/` (needs a go-ahead).
  - `fetch_website_content` in the subcon tool can reach loopback/LAN hosts.
  - 4-call-per-reply cap and 12 KB cycle budget are constants, not settings.
  - Notes are delivered on pull, so a note found while you're away waits for
    you to ask; deliver-on-reply deferred.
  - **Do not run both subcons on one profile.** The tool takes a flock on
    `<state>/subcon.lock`; the old in-olli subcon does not. Retire the old one
    (keep it under `#if 0`, remove exchange()/announcement wiring from
    `main.cpp`) only after the tool has been run for real on ron.
- **Hand-off state (2026-10-29, later):** old in-olli subcon switched off
  (`SUBCON_THINK_CYCLE_ENABLED = false` in `source/subcon_worker.cpp`, nothing
  else in `source/` touched; olli compiled, not yet run). `build/install_to_home.sh`
  now installs `subcon` with the other tools. Ron's 4 pending old notes were
  marked expired (backup: `~/olli_files_ron/subcon/queue.json.bak-20261029-before-drain`),
  so the old thread has nothing left to deliver or save. Full removal of the
  old subcon code (under `#if 0`) is still to do once the tool has run well.

### Two follow-ups after the subcon move (2026-10-30, built + tested, NOT committed, NOT installed)

- **Olli listener no longer drops bytes behind the register line** -
  `REMOTE_TOOL_LISTENER::poll()`, `source/remote_tools.cpp`. It used to do one
  4096-byte `read()` and keep only the first line, so anything a tool sent right
  behind `register` was lost silently before the fd was handed to `TOOL_REMOTE`.
  Now it reads the register line one byte at a time and stops at the newline, so
  the rest stays in the socket for the connection's real owner. Only `poll()`
  changed. Tested by running the real `poll()` from a scratch copy on a spare port
  against a fake client: 8/8 scenarios pass (extra line in the same write,
  several lines plus a partial one, register split across writes, CRLF, garbage
  and non-register first lines still rejected, client closing mid-line); the same
  harness on the original code fails 4 of those 8. The tool-side workaround
  (presence syncs after identity) is harmless and was left alone.
- **Subcon no longer queues "the problem is gone" as news** -
  `build_finding_prompt()` in `tools/subcon/reasoner.cpp`. Live (2026-10-29
  10:05), an empty timer list was queued as "worth telling": an earlier check had
  reported an unacknowledged timer, and the model took its disappearance for a
  change. Measured on qwen3:8b with the real comparison / "already told" text
  (84 calls): the old prompt queued 3 of 20 should-not-queue cases (all of the
  "now clear" kind) and caught 8/8 real findings; the new wording queued 0 of 20
  and also caught 8/8. A schema-based variant (model classifies the result first)
  was worse (2 of 20) and was not used. Probe scripts are not in the repo; sample
  size is small, so watch the next few days of notes.

### Subcon fetch limited to public addresses; old in-olli subcon retired (2026-10-30, built + tested, NOT committed, NOT installed)

- **`fetch_website_content` in `tools/subcon/internal_tools.cpp` refuses private
  destinations.** The model chooses the URL, and page text can try to steer it at
  `127.0.0.1` (Ollama, olli's web interface, the other tools), the LAN (router,
  Hue bridge), link-local, CGNAT (Tailscale), multicast or reserved space. The
  check runs in a libcurl `OPENSOCKETFUNCTION` on the address actually being
  connected to, so IP literals, hostnames that resolve to private addresses, and
  redirects are all covered. IPv6 and IPv4-in-IPv6 (`::ffff:`, NAT64) are judged by
  the IPv4 rules. `web_search` (a fixed API URL) is unaffected. Tested against the
  real code: 33 address-matrix cases, loopback / `localhost` / `[::1]` / the
  machine's own LAN address / `0.0.0.0` all refused with local servers confirming
  they never received a request, a redirect from an allowed hop to the LAN address
  refused (server saw only the first hop), a public page still fetched, and a
  control run with the guard off reaching the local server. Not covered: an
  `http(s)_proxy` environment variable (none here). **Olli's own
  `fetch_website_content` in `source/tools.cpp` still has no such limit** - not
  touched, awaiting a decision.
- **Old in-olli subcon retired, kept under `#if 0`** (the user's call, after a day
  of the tool running well on ron): `source/subcon_worker.h` and `.cpp` are wrapped
  whole; `main.cpp` has four `#if 0` spots (the `SUBCON_WORKER_CLASS` member, the
  PROPS / tool_worker / `thread_start()` block, the `exchange()` announcement
  hand-off, `thread_stop()`) and `main.h` the include. `source/subcon_tasks.h` is
  untouched (no longer included by anything compiled). To revert: remove those
  `#if 0` / `#endif` pairs and set `SUBCON_THINK_CYCLE_ENABLED` back to `true`. The
  `drains_events` flag in `olla.h` and `COMMS::busy` stay (generic). Smoke-tested
  the new olli build on a scratch copy of the claude profile with audio muted: chat
  round trip fine, no subcon activity in its log, clean `bye` (exit 0), crash log
  unchanged; ron's running session was not touched.

### Subcon trigger wording: "updates" instead of "on your mind" (2026-10-30, built + tested, NOT committed, NOT installed)

- The `get_subcon_notes` description in `tools/subcon/subcon.cpp`
  (`make_register_message()`) now teaches the model to call it for "any updates?",
  "give me an update", "update me", "what's new?", "catch me up", "anything I
  should know?", "any news?", "anything else?" and a general "status update"; it
  no longer leans on "what's on your mind?" (which still works). It tells the model
  NOT to use it for the status of one specific thing (lights, timer, time, who is
  home), because a bare "tell me the status" otherwise went to `get_clock_time` /
  `list_timers`. Chosen by the user: "update" as the safe trigger if "status"
  conflicts. Measured directly against qwen3:8b with the 21-tool list built from
  the sources (n=3 per phrase, 222 calls): old wording caught 23/36 general asks and
  9/12 follow-ups ("any news?" 0/3, "tell me the status" 0/3); the new wording 42/42
  and 12/12, and never took an ask that belongs to another tool (24/24). The real
  binary's registered text was checked identical to the tested one. Not yet seen in
  olli itself: needs a subcon restart on ron (olli re-reads the description when the
  tool re-registers - no olli restart needed).
- **Idea, parked (the user's, 2026-10-30):** offer the notes without being asked, at
  a natural moment - e.g. after finishing a request: "all lights are on, btw, there's
  a status update, should I read it?". Needs real work: subcon would have to tell
  olli that something unread is waiting (it is pull-only now, so this is the "busy
  signal"-style event channel the user already floated), and olli's reply path would
  need a hook that mentions it once after a tool result. Not started.

### Hue tool expansion (2026-10-30, built + tested on a fake bridge AND the real one, NOT committed, NOT installed)

- `tools/hue/hue.cpp` (README updated): `set_hue_light` takes several lights
  (`"Computer, Sink"`, `"A and B"`, a list), `"all"` + `except`, `brightness_change`
  (per light, skips lights that are off, never turns one on), `white`/`kelvin`
  (candle..daylight), and falls back to a saved **default fade**; new
  `set_hue_default_fade` (seconds / reset, saved in `hue_settings.json` as
  `default_transition_ms`, also used for scene loads). `list_hue_lights` now reports
  color or warm/cool white, effect, light type, **which saved scene the lights match
  now and which olli last loaded** (`hue_state.json`), the default fade and the saved
  scenes; `detail: "full"` adds models/firmware, bridge info, rooms/groups and the
  Hue app's scene names. This is the "better picture of the lights" for other parts
  of olli (pull only, by the user's choice; pushed live updates can be added later).
- Two fixes found while testing: a model sending `light_id` as a list crashed the
  whole tool (nlohmann `value()` throws on a wrong type; the original code had the
  same hazard for any wrongly typed argument) - lists are now accepted and the call
  handler is guarded so a bad call gets an error answer; and loading a scene that
  wants a light off sent its brightness/color too, which the bridge rejects when the
  light is already off (so an all-off scene "partially failed") - off lights now get
  only `on:false`.
- Tested end to end: the real `hue` binary in tmux with a fake olli, first against a
  fake Hue bridge that mimics CLIP v1's error cases (60+ checks), then against the
  **real bridge** (scratch HOME with copies of the claude profile's hue files; lights
  snapshotted and restored afterwards; ~45 checks, all pass): relative brightness,
  exact brightness, warm/cool white and kelvin on the color lamp, the friendly error
  for white/color on the two white-only lamps, several lights / `all` + `except` /
  list arguments, relative change skipping an off light, the 4 s default fade (accepted
  by the bridge as transitiontime 40; note the bridge only reports the final state
  after a fade, so the fade itself shows on the lamps, not in the API), instant
  override, loading away/home/slumber with correct "matches" status, and re-loading
  the current scene cleanly. Findings from the real bridge: it lists rejected fields
  first, and keeps reporting `alert: select` long after a flash (so only a running
  `lselect` is shown now); after a fade-out the light comes back at its old brightness.
  Real setup: Computer is the only color lamp; Sink and Sofa are white-only dimmable.
- Rejected fields are now caught wherever they sit in the bridge's answer (a color sent
  to a white-only lamp no longer hides behind an accepted "on") and are worded for the
  model: "this light does not support color temperature (it can only be turned on/off
  and dimmed)" instead of raw bridge JSON.
- Behaviors to know: a saved default fade also applies to presence's home/away light
  actions. A light whose name contains " and " plus other names in one list (e.g.
  "Lamp and Shade and Sink") is ambiguous and may not parse. Room/group control and
  recalling the Hue app's own scenes were deliberately left out.
- **Hue age check (2026-10-30, the user asked):** the bridge speaks Hue's CLIP v1 API
  over plain HTTP with the key in the URL. Signify's developer docs say v1 and v2 run
  side by side, v1 is "expected to be removed eventually", no date given; the user's
  bridge reports API 1.78 and everything works. Moving to v2 (HTTPS, a different data
  model, an event stream) would be a rewrite and isn't needed now - worth revisiting if
  Signify announces a v1 cutoff. A read of the older code found no throw/leak hazards
  beyond the two already fixed. One change: a multi-light command now stops after the
  first connection failure instead of trying every light (up to 16 s each). **Known,
  older limitation, not changed:** bridge requests run on the tool's main loop, so one
  request to a bridge that is connected but not answering can take up to 16 s (8 s
  timeout, retried once), longer than the 15 s heartbeat window - the tool then drops
  and re-establishes its link to olli and that call's answer can be lost. A refused or
  unreachable bridge fails in a few seconds and is fine. Fix, if it ever matters: do
  the bridge requests on a worker thread.

### Hue: "all off then all on" came back at the lowest setting (2026-10-30, reported by the user after install; fixed + tested, NOT committed)

- Cause (reproduced on the real bridge with raw commands): the bridge's group-0 action
  mishandles brightness for power commands. A group "off" throws away each light's stored
  brightness (to 1, or another wrong level - even with no fade, and even instant), and a
  group "on" with no brightness can bring lights up at odd levels (120 -> 12, 60 -> 2).
  The 10-second default fade made the first one total, which is how it showed. Sent to
  each light on its own, off/on keeps the level exactly, whatever the fade. My earlier
  real-bridge tests had only turned single lights off and on, so they missed it.
- Fix: in `set_hue_light`, an on/off with no brightness of its own is always sent light by
  light (`power_without_level`); only a command that states a brightness uses group 0.
  Colors/whites for "all" therefore also go light by light (power is implied).
- Tests: the fake bridge now models both quirks and has a regression test (distinct levels,
  10 s default fade, all off then all on, every light must come back at its own level);
  real bridge: 200/120/60 restored after fade off/on, instant off/on x3, "all except
  Computer" off then all on, and "all to 50%" still exact via the group path; the earlier
  full real-bridge suite still passes.
- Test-rig note: tools also connect to subcon (47603) and take the profile name it
  announces, so a scratch test hue tool running while the user's subcon is up switches to
  profile "ron". The rig now names its scratch profile "ron" for that reason.

### Voice: a spoken line now interrupts second-guess the way typing does (2026-10-31, tested live by the user - "ran great"; committed 481e697)

- Symptom (reported by the user): speaking while the second-guess "thinking" bubble was up
  showed the line on screen at once but did not stop the review; olli answered only after
  the review ended. ron's debug log showed the same thing three times in a row (23:13-23:16,
  each review ran to its end after the user spoke, then went on to a "go ahead" step and
  committed a follow-up to the history after the user had already moved on).
- Cause: typing interrupts on the first keystroke, seconds before Enter. A spoken line is
  one finished event, so its interrupt and its submission left in the same tick, and
  `ollama_system::input()` (olla.cpp) clears `comms.INTERRUPTED` while accepting the line -
  before `sidetrack.check()` runs - so second-guess never saw it.
- Fix, `IO_WORKER_CLASS::thread_main()` step 6 only: a transcript with text sets the
  interrupt right away but the line is held (`held_voice_line`/`voice_line_held`, locals above
  the loop) until `comms_buffer.INTERRUPTED` is false again, which means `exchange()` has
  handed the interrupt to the main thread. The main loop runs `exchange()` before
  `chat.input()` and `sidetrack.check()`, so the interrupt arrives a tick before the line.
  The on-screen echo is unchanged (still immediate). Costs a few ms per spoken line.
  "stop talking" (an empty event) and noise are untouched - only a transcript with real
  text is held, so nothing fires on noise.
- Web: first thought to have the same gap - checked later the same day, it does not (see the
  next entry). The user's live test (speak mid-review) ran well; "bye" by voice was tried
  but is not wanted anyway (see the next entry).

### Spoken "bye" ignored; in-olli subcon code removed; web interrupt checked (2026-10-31, built + quick live test by the user - voice "bye"/"goodbye" did nothing; NOT committed)

- Spoken exit phrases: `IO_WORKER_CLASS::thread_main()` step 6 now drops a transcript that is exactly
  "bye", "quit" or "Goodbye." (the same exact-match test `ollama_system::jump_input()` uses to exit),
  before it echoes, interrupts or reaches the chat. Typing them still exits. whisper normally
  writes "Bye." with a period, which never matched and still doesn't: it is an ordinary chat line.
  A dropped line leaves no trace on screen. The user tried both by voice: nothing happened.
- Removed `source/subcon_worker.h`, `source/subcon_worker.cpp`, `source/subcon_tasks.h`, the four
  `#if 0` blocks in `main.cpp`, the one in `main.h`, and the line in `source/CMakeLists.txt`.
  `tools/subcon/` has its own copy of `subcon_tasks.h` and does not use any of them. Still in git
  history, last present at commit 481e697. Docs updated (README.md, SUBCON.md, tools/subcon/README.md).
  Builds clean; the user then ran it briefly and it seemed fine.
- Cleanup afterward: the comments that pointed at the removed subcon (`olla.h`, `olla.cpp`,
  `comms.h`, `helper_olli.h`) now say it is gone. The `drains_events` flag in `olla.h` was only
  ever set to false by that subcon, so it is always true now; it is KEPT (as an opt-out for any
  future instance that shares tool_worker but shouldn't drain events) rather than removed,
  because removing it means re-indenting the live PART 5 event loop for no change in behavior.
  `COMMS::busy_count()` is still maintained but nothing reads it any more.
- Web interrupt: checked and no change needed. The web page already sends an interrupt ping the
  moment you start typing in its box (`/interrupt`, web_server.cpp ~270), the same as a keystroke
  on the keyboard, so a web submission does not have the voice gap. (The note in the 2026-10-31
  voice entry above saying web had the same gap was a guess made before checking, and was wrong.)

### Reply confidence: every Ollama reply now carries a summary of how sure the model was (2026-10-31, built + tested on the claude profile, NOT committed, NOT installed)

- `send()` (olla.cpp) now asks Ollama for `logprobs` on every call (top choice only) and keeps the
  probability of each generated token (`exp(logprob)`). `logprobs` is a sibling of `message` in a
  response/stream chunk, one entry per token; a chunk with reply text feeds `response_tokens`, a chunk
  with thinking text feeds `thinking_tokens` (both on `ChatResult`, not saved anywhere). A chunk with
  neither (a tool call) is skipped.
- `Confidence` (olla.h) = `present`, `tokens`, `mean`, `lowest`, `below_half`; summarized from the reply
  tokens and copied onto the assistant `Message` (`Message::confidence`). Saved in `history.json` only
  when `present`; old history files without the key load fine (`.value()`), and an older build reading
  a new history file ignores the key. Not sent to the model, not shown on screen, not spoken.
- Debug log: one line per reply in `debug_full_history.txt`, e.g.
  `confidence: mean 0.93, lowest 0.0757 (" ref"), 2 of 30 tokens under 50%`.
- Left `present == false` on purpose: tool-call-only replies, and any structured-output reply (a
  `response_format` was given, e.g. second guess's `{"needs_correction":...}`). Found in testing: the
  grammar forces such a reply's opening tokens (`{"`, `{`, ` "`), and the model's own probability for
  those is ~0, so the lowest/mean over a structured reply is meaningless (`_cor` at 0.0000). The answer
  word itself IS meaningful (a yes/no/maybe test gave `maybe` 0.65 for "is 161% isopropyl alcohol
  possible", `yes` 1.00 for "is the sky blue"). `response_tokens` still holds every token, so a caller
  can read the answer word's own probability.
- What it is NOT: a truth score. It is the model's own certainty about each word it picked; a model can
  be 100% sure of something wrong. Untested against real right/wrong olli answers.
- Idea discussed, NOT built (user prefers no helper function): a `YesNoMaybe answer` member on
  `ChatResult` (value 1 = yes, -1 = no, 0 = maybe, plus the answer word's confidence), filled inside
  `send()` only when `response_format` equals a shared yes/no/maybe schema constant, so callers read
  `last_received.answer.value` and nothing else. Use it on a throwaway instance (the question and
  one-word JSON answer land in that instance's history).
- Also seen while looking: second guess's stage-5 correction sometimes answers with the raw
  `{"needs_correction":false}` JSON, which streams to the screen/TTS and is committed to the main
  history as a real reply (8 lines in ron's chat logs 30-31 Oct, and one in `history.json`). Fixed
  the same day - see the next entry.

### Second guess: stop the correction step answering with a copy of the JSON verdict (2026-10-31, built + tested, committed with the entry below it)

- Cause: stage 5 (the "Go ahead - correct what was wrong..." call) runs in the same private conversation
  as stage 4's structured `{"needs_correction":true}` reply. The model sometimes imitates that shape and
  answers the correction prompt with `{"needs_correction":false}`. Stage 5 streams live, so it reached the
  screen and TTS, and stage 6 then committed it to the main history as a real reply. Chaining off that
  committed message is also a likely part of why a review sometimes ran many passes in a row.
- Reproduced straight against Ollama (qwen3:8b, think on, all 18 tool defs, repeat_penalty 1.3, the exact
  stage-5 conversation): the raw JSON came back 2 of 60 times with the JSON turn in the conversation and
  0 of 60 with it replaced by a plain sentence. Small numbers - the effect is suggestive, not proven. In the
  dog scenario (40 calls each) the reply used a tool 33/40 as before and 29/40 with the fix; that gap is
  within noise but worth watching.
- Fix: `SIDETRACK_CLASS::run_second_guess()`, stage 4's "not done" branch, just before the stage-5 call:
  the last assistant message in `SIDETRACK_CHAT_INSTANCE.history` (the JSON verdict) is rewritten to
  "Review result: this reply needs correction." That history is second guess's private copy, so the main
  chat history and the DONE-check call itself are untouched. No lock needed (the instance is not
  processing at that point).
- Live check on the claude profile: a request the model could not fully honor made stage 4 answer true,
  stage 5 replied in plain text, it was committed, and `history.json` has no `needs_correction` text. One
  live pass cannot show the rate dropped (the leak is only a few percent) - check ron's chat logs after a
  few days of use for lines that are exactly `{"needs_correction":...}`.

### Mail tool, first version: a standing "when new mail arrives, do X" rule for one Gmail inbox (2026-10-31, built + tested against a FAKE IMAP server, NOT run against real Gmail, NOT committed, NOT installed)

- New `tools/mail/` (mail.cpp, Makefile, README.md; added to `build/install_to_home.sh`, TOOLS.md). One tool,
  `set_mail_action` (`announce`, `action_tool`, `action_arguments`, `clear`; no arguments = show the rule).
  Modeled on the clock's timer: it sends the same `event` (optional `message` for olli to say in character,
  optional prepared `action` olli runs itself; an empty message means no narration). Decisions the user made:
  standing rule (survives restarts), announce nothing about the mail itself, Gmail app password, Inbox only,
  check once an hour.
- Read-only by construction: the only IMAP command sent after login is `STATUS INBOX (UIDNEXT UIDVALIDITY)`.
  It never selects the mailbox or fetches a message, so it cannot see a sender, subject or body. "New mail" =
  UIDNEXT went up; a UIDVALIDITY change resets the baseline silently; the first check only sets the baseline.
  TLS to imap.gmail.com:993 only (loopback test override `--test-imap-port` is plain IMAP to 127.0.0.1 only),
  64 KB reply cap, 15 s connect / 30 s total timeouts, runs on a worker thread so it can't stall the heartbeat.
  Credentials: `<profile>/mail/credentials.json`, refused unless owner-only (chmod 600); a placeholder is created
  on first run. A wrong password backs off for at least an hour (no lockout).
- Why the rule is safe to let the model set: the action is chosen when the rule is set, so an email can only
  trigger it. `set_mail_action` can't be the action of a rule. Events go to olli only; subcon can reach the tool
  but `set_mail_action` is not on subcon's read-only allowlist.
- Tests (scratchpad `mailtest/t_mail.py`, scratch HOME, fake olli on 48601, fake plain IMAP on loopback; never the
  real 47601/47603): 29 checks, passed twice - placeholder credentials, refusing open-permission credentials
  (found and fixed a bug: the problem was only logged once per run), baseline, event with announcement + action,
  fires once per arrival, clear, action-only (empty message), renumbered inbox, junk arguments, a rule can't run
  itself, restart keeps rule and state, event held while olli is away then delivered once, wrong password backs off.
  Wire note: an error answer is a `result` message with an `error` field.
- NOT verified: a real Gmail login. The one assumption is that libcurl's custom `STATUS` request returns Gmail's
  untagged `* STATUS "INBOX" (UIDNEXT n UIDVALIDITY n)` line to the write callback, as it does against the fake
  server. First real run: put credentials in `~/olli_files_ron/mail/`, run `./mail --poll-seconds 60`, and watch
  its output for "first check - baseline set".
- Not built yet (discussed): a second, read-only command that fetches headers for subcon's "personal or
  important" judgment (needs a decision on what may be spoken), IMAP IDLE push, a subcon task for mail.
- Test-rig note: olli (ron) and subcon were running during testing, so the tool has `--olli-port` and
  `--subcon-port` (test-only) to talk to fake servers instead.

## 2026-11-01 - `[IF]`/`[ELSE]`/`[MAYBE]`/`[ENDIF]` in .task scripts, and `ChatResult::answer`

- `olla.h`/`olla.cpp`: `struct YesNoMaybe { int value; }` (1 yes, -1 no, 0 maybe), `ChatResult::answer`, and
  `YES_NO_MAYBE_FORMAT` (schema `{"answer": "yes"|"no"|"maybe"}`). `send()` resets `answer` each call and, only when
  called with `response_format == YES_NO_MAYBE_FORMAT`, reads the reply into it. An unreadable reply leaves 0 (maybe)
  and writes a line to the debug log. No signature changes (send() already had `response_format`). No confidence value
  on the answer yet; the notes' token-probability idea ("maybe" when the answer word scores low) is NOT built.
- `tools_task_script.h/.cpp`: new markers `[IF]<question>`, `[ELSE]`, `[MAYBE]`, `[ENDIF]` (see AUTOMATIONS.md);
  new states `EXECUTE_IF`, `WAIT_IF_RESPONSE`; new `command_if`, `command_skip_to_endif`, `command_wait_if_response`;
  three small static scan helpers (nesting-aware, forward only). `command_execute_command` also handles `EXECUTE_IF`:
  same send, plus the format, with `stream_output` off for that one call (otherwise the screen/TTS gets the raw JSON).
  `tools.cpp` was NOT changed - `i` was already passed by reference, so a jump is just setting `i`.
- Found in testing: the whole instance history is handed to the main chat when a script ends, so the raw
  `{"answer":"yes"}` replies showed up there and the main chat quoted them. Fixed in `command_wait_if_response`:
  the reply in history is rewritten to `Answer: yes` right after it is read (same fix as second guess's verdict).
- A missing `[ENDIF]` stops the script with a `SCRIPT ERROR` line when that `[IF]` is reached, not at load time
  (the loader, `tools_helper.cpp`, was out of scope). Possible later: check every script at load time.
- Tests (scratch copy of the `claude` profile, new build, audio muted; ron untouched): yes/no each ran only their own
  branch; nested `[IF]` in both the yes and no branch; missing `[ELSE]`/`[MAYBE]` skipped to `[ENDIF]`; branches in
  `[MAYBE]`-then-`[ELSE]` order; `[IF]` without `[ENDIF]` stopped with the error; "maybe" reached on "Is Pluto a
  planet? Answer maybe if experts disagree." (qwen3:8b rarely says maybe without that wording - "Will it rain in
  Nashville on March 3rd, 2031?" got "no"). A normal line after an `[IF]` came back as normal text, not JSON.
- Not tested: `[IF]` combined with `[WAIT_FOR_RESULT]` / `DELAY_TOOL_RETURNS`, `[ASK]` inside a branch, and a user
  interrupt while an `[IF]` is waiting. Not committed.

## 2026-11-01 (later) - `lighthouse_adventure.task`, and what it taught about writing `[IF]` questions

- New `sample_scripts/lighthouse_adventure.task`: branching text adventure, three choices, seven endings, nested
  `[IF]`. No code changes for this; it only uses `[IF]`, `[ASK]` and plain/`[PRINT]` lines. Not installed to any
  profile's `scripts/` yet (ron still runs the old build; an old build would treat the `[IF]` lines as plain text).
- Real play-throughs on the scratch `claude` profile, one game at a time: win (door, stairs, lamp) -> ending 1;
  refuse the lamp -> 2; cellar -> 4; maybe at the stairs (nonsense) -> 5; walk away -> 6; nonsense at the door -> 7.
  Ending 3 (nonsense at the lamp) was not played; a direct probe gave `maybe` 9 of 10.
- Finding (important for anyone writing `[IF]` questions): qwen3:8b is very sensitive to the question's wording.
  Measured against the real conversation, 10 runs per input:
  - "Did the player choose to go inside? Answer maybe only if you cannot tell." -> `maybe` for a player who plainly
    walked in (9 of 10 in one run). Do not use this wording.
  - Bare "Did the player ...?" -> never `maybe`; answered `yes` to nonsense.
  - What worked (50 of 50): "Answer yes if <A>. Answer no if <B>, for example <examples>. Answer maybe only if the
    player's message was unrelated or made no sense." The examples after "no" mattered ("staying outside, or
    waiting" - without them waiting outside came back `maybe`).
  - Known weak spot: at the stairs, "go back outside" is still judged `yes` under every wording tried. Narrowing
    what the player is asked ("Take the stairs up, or the trapdoor down?") is the practical fix.
  - Same question can give a different split from one session to the next (the identical request gave 7 yes / 3 maybe,
    then 1 yes / 9 maybe) - judge a wording by 10 runs over several inputs, not by one run.
- Not changed, but worth knowing: the model's answer to an `[IF]` question stays in the script instance's history as
  `Answer: yes`. A direct probe found no sign that earlier answers bias later ones.
- Test-rig lesson: when driving an interactive script from outside, never type a command until the previous game is
  finished and waiting - my driver typed "run ..." into a game that was waiting for an answer, which put junk in that
  game's history and produced a false "cellar -> yes". Debug log entries from two games running at once also share one
  label (`task-runner:lighthouse adventure`) and interleave, so they can't be told apart afterwards.

## 2026-11-01 (later still) - `[END]`

- New `[END]` marker (`command_end()`, tools_task_script.h/.cpp): sets the state to DONE from anywhere, including inside
  an `[IF]` branch. The normal end-of-script wrap-up (held tool results, report to the main chat) still runs. No
  signature changes; `[ENDIF]` is not confused with it (the closing bracket is part of the match).
- Tested on the scratch `claude` profile: an `[END]` in an untaken branch does nothing, one in a taken branch stops the
  script, and a bare `[END]` stops a plain script after its first line.
- `lighthouse_adventure.task` was NOT changed to use it (it already works as tested).
- Design agreed with the user, NOT built: `[SUB:name]` ... `[ENDSUB]` / `[GOSUB:name]` / `[RETURN]`, definitions skipped
  when the main flow falls into them, top-level only, no arguments, call stack = `std::vector<size_t>` of return line
  indexes (one local in handle_tool()'s loop, passed to advance_script_state() and command_get_command() - the one
  accepted signature change), depth cap (about 16) that stops with a SCRIPT ERROR, undefined name caught when the
  GOSUB is reached. Main use: flat scripts, shared endings, and re-asking a room on "maybe" by calling itself.

## 2026-11-01 (night) - subroutines: `[SUB]`/`[ENDSUB]`/`[GOSUB]`/`[RETURN]`

- Built as agreed (see the previous entry): `command_sub`, `command_gosub`, `command_return`, a small `find_sub`,
  `MAX_GOSUB_DEPTH = 16`. Call stack is a `std::vector<size_t>` of return line indexes, a local in
  `handle_tool()` (tools.cpp) passed through `advance_script_state()` -> `command_get_command()` - the one accepted
  signature change; nothing else in tools.cpp changed. The [IF] block scans now stop at `[ENDSUB]`/`[SUB:` so an unclosed
  `[IF]` in a sub is an error instead of matching an `[ENDIF]` elsewhere.
- Tested on the scratch `claude` profile (scripts gs_*.task, scratch only): call/return order with nested calls and a
  second call of the same sub; early `[RETURN]`; `[END]` inside a sub; undefined sub; runaway self-call (exactly 16
  runs, then the error); stray `[RETURN]`; nested definition; unclosed `[IF]` in a sub; a sub containing a real
  `[IF]` called twice; a sub that calls itself on "maybe" and asks again (maybe -> retry -> yes -> one clean unwind).
  A full lighthouse game still plays (win path -> ending 1).
- Found while testing, fixed in `command_wait_if_response`: rewriting the `[IF]` reply to "Answer: yes" in the script's
  history (my earlier fix) was itself copied - after a retry the narrator answered a plain line with "Answer: yes".
  The question and its answer are now REMOVED from the history instead; the report to the main chat no longer lists
  them either. Side effect: `[FILE_APPEND]` right after an `[IF]` appends the raw answer (documented in AUTOMATIONS.md).
- Not done: `lighthouse_adventure.task` was not rewritten to use subs (it still works as is); no sample script uses
  `[SUB]` yet; a missing `[SUB]` name is only caught when its `[GOSUB]` is reached, not when the script loads.

## 2026-11-01 (night, later) - `haunted_lighthouse.task`: the adventure rebuilt with subroutines

- New `sample_scripts/haunted_lighthouse.task` (NAME `haunted lighthouse`): one `[SUB]` per room and per ending, flat
  layout, `[END]` at every ending, a "maybe" at the door (`shore_choice`) or the hall (`hall_choice`) retries by calling
  itself, "maybe" at the lamp is an ending. Five endings (the old maybe-endings became retries). The original
  `lighthouse_adventure.task` is unchanged. Not installed to any profile's scripts/ by me.
- All five endings reached in real play on the scratch `claude` profile, a fresh olli per game after a driver
  desync: win with a gibberish retry at the hall (1), refuse the lamp (2), gibberish at the lamp (3), cellar (4),
  walk away (5). The door retry was seen in an earlier game (gibberish -> maybe -> "Try again" -> yes); the hall retry
  in the final one.
- Finding 1: two similar names (`lighthouse adventure` / `lighthouse adventure 2`) made the main chat drop the "2"
  and run the original - several of my first "new script" results were really the old script (spotted by "ENDING 6 of
  7" in a five-ending game). Renamed. Check which script ran before trusting a result.
- Finding 2 (wording): with the real hall conversation, "Did the player go up the stairs? ... no if the cellar" never
  produced `no` (cellar and "outside" came back `maybe`, 8 of 8, across five wordings). Turning it around to
  "Did the player go down into the cellar? Answer yes if they did. Answer no if they went up the stairs or went
  somewhere else instead. Answer maybe only if the message was gibberish or unrelated to the lighthouse." gave
  gibberish maybe 8/8, stairs no 8/8, cellar yes 8/8, outside no 8/8. Ask [IF] questions in the positive.
  Side effect of the new wording: "go back outside" at the hall now means "no" = up the stairs.
- Finding 3: the debug log (`debug_full_history.txt`) is overwritten at each olli start, so a failing game's exact
  conversation is lost unless you copy the file right after the game.
- Test-rig lesson (again): `pkill -f <pattern>` inside a command whose own text contains the pattern kills that command
  (exit 144). Use `ps ... | grep "[p]attern"` or kill a known PID.
- ron was found stopped during testing (clean "Chat Ended", chat log ends "Ron: bye" at 01:33:59 after the adventure's
  text from the old build). The user confirmed afterwards that they stopped it on purpose to stay out of my testing;
  my first guess (that they were playing the game on it) was wrong. Not part of any test.

## 2026-11-02 - `[ECHO_INPUT:on/off]`

- Problem (user's): a script prints `INPUT: <line>` (plus a dashed line) for every line it sends to the model, so a game
  shows (and, with TTS on, speaks) the narrator's instructions and the `[IF]` questions. The user's observation that
  made the fix simple: `INPUT_FROM_USER` is only the handoff to `send()` (it clears it), so that echo is the only way
  a script line reaches the screen.
- Change: `COMMS::ENABLE_ECHO_INPUT` (comms.h, default true, copied in `operator=`), `command_echo_input()`
  (tools_task_script.h/.cpp, same shape as `[TTS_OUTPUT:...]`), and one `if` around the echo in
  `command_execute_command()`. Per-script, because a script's `instance_comms` is created fresh for each run (the flag
  can't leak into the main chat). No signature changes. Agreed with the user over a per-line `[QUIET]` prefix.
- Tested on the scratch `claude` profile: echo on (INPUT line + dashes shown), off (nothing but the reply, also for the
  `[IF]` question), on again (shown again). `ANSWER:` is deliberately still shown - the user's "next topic".
- Not done: no sample script uses it yet (haunted_lighthouse.task would be the natural one); not tested by ear that the
  spoken echo is gone too (the test run was muted), only that it is no longer written to the channel the speech reads.

## 2026-11-02 (later) - `ANSWER: yes/no/maybe` line no longer shown

- `command_wait_if_response()` (tools_task_script.cpp): the `instance_comms.INPUT_FROM_LLM.set("ANSWER: ...")` line is
  commented out, with a note. Reason (user's call): the line lands after the narration it judges, and in a game
  "ANSWER: no" after "stairs up" reads as wrong (the hall question is about the cellar). The `[IF]` still works exactly
  as before; only the printed line is gone. `(void)instance_comms;` keeps the build quiet (it is -Werror) and the
  signature unchanged. AUTOMATIONS.md updated. If seeing the answer is needed again: an on/off switch like
  `[ECHO_INPUT]`, or a line in the debug log (`DEBUG_LOG_CLASS::log_event`).
- Checked while looking into the "order" question: nothing is lost or reordered on screen; a narrator reply that
  looked cut off was only a screen line wrap. The real order is: typed line -> narrator replies to it -> `[IF]`
  judges the exchange -> next block. The reply is therefore written before the branch is known.

## 2026-11-02 (night) - an `[IF]` right after an `[ASK]` judges what the player typed

- Problem (user's): after `[ASK]` the typed line was sent to the narrator as a normal turn and the narrator replied;
  the `[IF]` then judged that reply, i.e. the story's progress, not the player's answer. "ANSWER: no" after "stairs up"
  looked wrong for the same reason.
- Change (tools_task_script.h/.cpp, no signature changes): `advance_script_state()`'s `WAIT_ASK` case checks whether the
  next line is `[IF]`; if so it calls the new `command_wait_ask_for_if()` instead of `command_wait_ask()`. That helper
  does the usual Enter/keyboard restore, runs `command_if()` (so the block's `[ENDIF]` is checked first), adds the typed
  text to the instance's history as a user message with no reply (under `history_mutex`, and logged to
  debug_full_history.txt like any message `send()` adds), and leaves the state at `EXECUTE_IF`.
  `command_wait_if_response()` is unchanged: it already removed only the question + answer, so the player's words stay.
  `[ASK]` followed by anything else is unchanged.
- `haunted_lighthouse.task` (repo copy only): the two branches that carry the story on now start with
  "React to what the player just did, in one sentence." Header comment explains the pattern.
- Tested on the scratch `claude` profile: full game with a gibberish retry then the win (the wording and order are
  right: typed line, reaction, next room); door "I tiptoe inside very slowly, holding my breath" -> logged history
  shows the words before the question, and the reaction mentions the footsteps/silence; cellar path -> ending 4;
  `[ASK]` + plain line unchanged (pineapple test).
- Behaviour change to know about: every `[ASK]` followed by `[IF]` on the new build (both lighthouse scripts in ron's
  profile) now skips the narrator's reaction unless a branch asks for it. `lighthouse_adventure.task` was NOT updated.
  ron's copy of `haunted_lighthouse.task` was updated to match the repo copy at the user's request (02-Nov night); the
  user will test it after installing the new build.
- Not tested: `[FILE_IN]` fallback followed by `[IF]`.
- Future idea (user's): pulling parts out of an answer ("did the user enter one or two names? first word = first name,
  last word = last name"). Needs real variables ([SET], sketched in the disabled code in command_get_command) and an
  extraction call with its own response_format (a schema with the fields wanted), not yes/no/maybe. Not designed yet.
- Test-rig lesson, again: `pgrep -f <pattern>` inside the waiting command matches itself, so the wait never ends. The
  user noticed ("im not seeing anything running"). Poll a marker line in the output file instead.

## 2026-11-02 (late) - the player's words repeated inside the `[IF]` question

- Found in the user's own game on ron: "climb the stairs" at the hall was judged `yes` to "Did the player go down into
  the cellar?" and the cellar ending played. Replaying that exact conversation (rebuilt from ron's debug log): 6 of 20
  wrong with the question as it was. The narrator's door reaction in that game also said the staircase was
  "descending", which probably did not help.
- What was tried on that exact context (10 runs per input, 6-7 inputs): the current question wording was the best of the
  rewordings (3-4 wrong in 60-70); "The player was asked ... yes if the trapdoor" and a "judge only the last message"
  wording were much worse (20-38 wrong). Repeating the player's words inside the question message ahead of the same
  wording: 0 wrong in 70.
- Change (command_wait_ask_for_if, tools_task_script.cpp, two lines + a comment): `current_input` becomes
  `The player's answer: "<typed>"` + newline + the script's question. The words are still also added to the history as
  their own message, and the question (with the quote) is still removed after it is answered.
- Verified through the real engine (scratch claude profile): the logged question carries the quote; "climb the stairs"
  gave `no` both times it was asked; the game reached Ending 2. NOT re-run on ron by me.
- Test-rig lesson: counting lines in `tmux capture-pane -S -9000` breaks once the pane's history limit (default 2000
  lines) is exceeded - counts DROP as old lines scroll off, so "wait until count > N" times out in the third game of a
  session. Use a marker file/counter or a fresh session per game.
- Still model-dependent: the model is wrong sometimes. If a short answer is judged wrongly again, the next steps would
  be asking the model to choose between the two named options instead of yes/no, or a keyword pre-check. Not built.

## 2026-11-03 - timed `[ASK]`, `[RUN:name]`, `count_subcon_notes`, `wellness check`

- **`[ASK:seconds]` / `[ASK:seconds,sub_name]`** (tools_task_script.cpp: `command_ask`, `parse_ask`,
  `command_ask_timed_out`; the start time lives in a local `ask_deadline` in `handle_tool()`, tools.cpp, passed down the
  same way `call_stack` is). No answer in time: the script ends, or calls the sub like `[GOSUB]` and resumes after the
  whole `[ASK]` block (a following `[IF]...[ENDIF]` is skipped, there is no answer to judge). A plain `[ASK]` still waits
  forever. A bad header (`[ASK:abc]`) stops the script with a `SCRIPT ERROR`. The deadline is cleared when the wait
  ends, so it cannot leak into the next `[ASK]`. The sub-call part repeats about ten lines of `command_gosub`'s
  checks (find the sub, depth cap, push the return line) so as not to change `command_gosub`'s signature.
  Not done: the text the player was halfway through typing stays in the input box after a timeout.
- **`[RUN:task name]`** runs another task to completion, then carries on (SCRIPT_STATE::RUN_TASK; handled in
  `handle_tool()`'s loop like `WAIT_TOOL_RESULT`, because starting a task needs `handle_tool()` itself). It calls
  `handle_tool()` again with a made-up tool call id, so the inner task gets its own instance and report. Depth capped at
  4 tasks inside one another (`run_depth` member, `MAX_RUN_DEPTH` in tools.cpp); an unknown name stops with a
  `SCRIPT ERROR`. `found_task` in `handle_tool()` is now a copy instead of a reference: the nested call reloads
  `task_manager.TASK_LIST` (it starts with `clear()`), which would have left the outer script reading freed memory.
  A plain line like "run the wellness check" in a script has that same danger and is unreliable (the model has to call
  the tool), which is why this is a real command. The inner task starts with default settings, so an outer
  `[TTS_OUTPUT:off]` does not carry in. Tested: outer runs inner and continues, unknown name, a task running itself
  (stopped at the cap). Not tested by me: `welcome home` calling `wellness check` (user ran it and said it was fine).
- **`count_subcon_notes`** (tools/subcon: subcon.cpp, reasoner.cpp/.hpp `count_notes()`): how many notes a pull would hand
  over; nothing marked delivered. Tested against a fake olli with a scratch queue (2 pending + 1 delivered: count 2,
  pull still gave both, count 0 afterwards, unknown tool name an error). The installed `~/olli/subcon` has to be
  rebuilt and restarted for the tool to exist.
- **`sample_scripts/wellness_check.task`**: counts the notes (`[IF]` ends the script on none or unclear), asks
  "Are you there?" for a minute twice, then offers the subcon update. Renamed from "subcon check in", which the main
  chat kept confusing with the subcon tool (it ignored or misrouted the command).
- Found while testing, NOT fixed: in a freshly started olli the main chat sometimes never answers the first message
  sent around the startup self-review (the message is logged, no reply, no tool call). The older installed build does the
  same, so it is not from these changes. It cost most of an hour of test-rig confusion; send the first command
  early (about 15-20 s after start) or after the review has finished, and check the debug log before blaming a script.
- Seen once on `ron`, not investigated further: the model wrote `<speech>...</speech>` around its replies. Nothing in the
  source writes it, and the bare model did not do it in five tries; treated as a model quirk. A restart with a fresh
  history clears it.
- Test-rig lessons repeated: `pkill -f` patterns match their own command line (and `pkill -x subcon` would hit the
  user's real one: use the PID from `$!`); a background `until` loop is the way to wait, not `sleep`.

## 2026-11-04 - model thinking is logged to debug_full_history.txt

- `ollama_system::send()` (olla.cpp) now writes whatever the model thought as its own record,
  `=== <label> / thinking ===`, just ahead of the reply's `assistant` record. Written even when the reply that follows
  is empty (a pass that thought and said nothing is the case worth reading). No length cut.
- In practice that is the second-guess pass (`sidetrack-second-guess`, thinking on, sidetrack.cpp): both its review
  turn and its structured `needs_correction` check. The main chat, consolidation and script instances run with thinking
  off, so they log none. Anything that turns thinking on later gets logged automatically.
- Asked for by the user to help read second-guess loops and what it does with tools while reviewing.
- Compiled only; not run by me (ron was up). To check: after any main-chat reply, the debug log should show a
  `sidetrack-second-guess / thinking` record before that pass's `assistant` record.

## 2026-11-04 - `remember_note` (internal tool): notes saved as files in the Olli_Remembers collection

- New `TOOL_REMEMBER` (tools.h/.cpp, registered in olla.cpp next to `TOOL_WEB_SEARCH`). Tool `remember_note(text,
  title?, about_date?, about_time?)` writes one small text file per note into
  `<profile>/collection/Olli_Remembers/`, named `YYYY-MM-DD_HHMM_<slug>.txt`. Nothing talks to RAG: rag_tool's normal
  10-minute folder sync imports the file, so a new note is searchable after up to ten minutes.
- File layout: `Remembered note: <title>`, `Saved: <time> (<weekday>)`, optional `About: <date> <time> (<weekday>)`, a
  blank line, then the user's words exactly as given. The header lines are there on purpose: a note can be a few words,
  and they give the search something to match.
- The code, not the model, stamps the save time and works out weekdays. `about_date` must be a real YYYY-MM-DD date
  (Feb 30 is refused), `about_time` a 24-hour HH:MM and only with a date; text is limited to 5000 characters. Failures
  come back with the same "did NOT succeed" framing web_search uses, so olli can't say it saved something it didn't.
- The tool description tells the model to get today's date from the clock tool (`get_clock_time`, format
  `%Y-%m-%d %A`) for "next Tuesday"-style dates, and to leave `about_date` out when unsure.
- Small files are not skipped by the importer: only the `conversations` collection has a minimum length (30 words), and the
  repeated-text filter only looks at chunks of 20 words or more.
- One-time setup: the collection must exist in the database (rag_admin, "Create collection", name `Olli_Remembers`),
  otherwise the sync reports the folder as an orphan and never imports it.
- Tested: the date, time and file-name helpers on their own (real dates, Feb 30, month 13, short or trailing-text
  input, a leap year, a path-traversal string). NOT tested end to end - ron was running, so no second olli was started.
- Not built: listing notes by date, forgetting a note (delete the file for now), reminders when a date is near (a
  possible subcon task later).

## 2026-11-04 (later) - `remember_note`: stray notes from second-guess, stricter wording, `context` field

- Found in a live test on ron (debug_full_history.txt, 05:34-05:42): the main chat saved the birthday note correctly, but
  the sidetrack-second-guess pass (which has every tool) saved two stray notes of its own, "correcting" a reply by saving it,
  one with `about_date` 2023-11-04 because it assumed the year without checking the clock. The model also faked a
  "reminder" with a one-year `set_timer` (real reminders are still not built; the user did not mind that part).
- Not done: per-instance tool blocking (the user says there is no way to stop a tool in one instance without a big rewrite).
- Done, all inside TOOL_REMEMBER: (1) the tool description now says to save ONLY on a clear, direct request, never because
  dates/people came up, never to correct or repeat an earlier reply, and to ask when unsure; (2) new optional `context`
  parameter (max 1000 characters): olli's own one-or-two-sentence explanation with pronouns resolved and missing details
  stated as not given, written to the file as `Context (olli's wording): ...` above the user's untouched words, so
  "his birthday is the 28th" is still understandable later.
- Considered and skipped: a second model call asking the tool "should I store this?" (same model judging itself, adds
  delay; revisit if stray notes still get through) and the code copying the user's last message verbatim (would not resolve
  "his").
- Compiled only; NOT tested live. To check on the claude profile: talk about birthdays/dates without asking to remember
  anything (no note should appear, including from second-guess), then say "remember his birthday is the 28th" after
  naming a person (the note should carry a Context line naming them).

- Live test on the claude profile (same day): date chat alone saved nothing; `context` correctly resolved "his" to John Doe.
  Found: the model invented `about_date` 1980-03-28 for "his birthday is the 28th" (month made up, year borrowed from his
  birth year) and told the user "March 28th", contradicting its own context line ("month not given"). Also saved on "by the
  way" with no explicit remember request (gray area). Fix: `about_date` description now says to include it only for a
  complete date or a relative one, never fill in or borrow a missing part, and put partial dates in `context`. Wording
  only; re-test needed (same John Doe script, plus a partial date, then a full one like "remember his birthday is June 28, 1980").

- Wording alone did not stop the invented date (re-test: still 1980-03-28 for "the 28th"), so `TOOL_REMEMBER` now checks it in
  code: new static `note_date_backed_by()` (tools.cpp). `about_date` is accepted only if the user's words (the note `text`
  plus the latest user message in this instance's history, deliberately not older ones - a birth year mentioned earlier is
  what got borrowed) hold a relative date (today, tomorrow, next, weekday names, days/weeks/months) or all three parts of the
  date (year, day, month as a name/3-letter abbreviation/number). Otherwise the save is refused with the usual "did NOT
  succeed" framing and nothing is written. `save_note` gained a `user_words` parameter; `handle_tool` builds it. Rough check,
  not airtight (looks for the parts, not their order). Unit-tested on its own, 13 cases (partial date, borrowed year, ISO,
  m/d/y, "Jun 28 1980", sept, tomorrow/next Tuesday/in 3 days, wrong year) - all pass.
- Live on the claude profile: partial date refused (olli told the user the save failed and did not retry without the date -
  the refusal text asks for a retry, the shared failure framing says to tell the user; left as is); full date saved
  ("December 3, 2026 at 2:30 pm" -> `About: 2026-12-03 14:30 (Thursday)`).
- STILL OPEN, deliberately not fixed: the second-guess pass can still save stray notes. Live on the claude profile it
  judged "John Doe was born in 1980" wrong, claimed it had "not correctly used remember_note", and saved a note nobody asked
  for. The wording in the tool description did not prevent it. A fix would refuse remember_note when the calling instance's
  `debug_label` is "sidetrack-second-guess" (only `TOOL_REMEMBER::check` would change), but the user chose to keep this
  change to just adding the tool, not to reach into other code. Per-instance tool blocking in general would need a bigger change.

- Live bug found by the user on ron: "heres another thing to remember. when i buy oil for the car, it can be 5w30 or 5w20."
  failed, while "try to remember my favorite color is cyan" worked. Cause: for the oil fact the model stamped today's date as
  `about_date`, the date check refused it, and the refusal cost the user the whole note (it only worked after a retry).
  Fix, in `TOOL_REMEMBER::save_note`: an `about_date` (and `about_time`) the user's words do not back up is now DROPPED and the
  note is still saved; the result says "NOTE: the date ... was NOT recorded ... saved without a date" so olli doesn't claim
  one. A malformed date/time (not YYYY-MM-DD / HH:MM) is still a hard error. The `about_date` description also now says to use
  it only for a note about a particular day. Live-checked on the claude profile: oil fact, cyan, and "sister's birthday is
  the 14th" all saved on the first try, none with an About line or an invented date; second-guess made no tool calls.

## 2026-11-06 - `rag_find_text`: exact-match lookup so subcon can find reminders by date

- Why: subcon's notes task used `rag_search` (similarity, fixed top 5), which cannot find "reminders dated tomorrow" among
  hundreds - embeddings do not compare dates. The user wanted the LLM to stay in charge (not subcon reading the folder
  itself), so the fix is a new call in the rag tool: `rag_find_text {collection, contains}` (tools/rag/rag_tool/rag_tool.cpp:
  registration + `handle_find_text` + one dispatch branch). Literal, case-insensitive substring over each document's full
  stored text; nothing in it knows what a reminder is. No change to rag_db (uses the existing `list_documents`).
- Output sized for subcon's 8192-token context (its own cap is 6000 bytes per tool result): match count FIRST (so a
  downstream cut-off keeps the warning), max 25 entries, max ~4500 bytes, "NOT ALL ARE SHOWN" when truncated.
- Subcon notes task (`tools/subcon/subcon_tasks.h`, `how_to` only; `required_tools` deliberately unchanged so an old
  rag_tool does not hide the task): get_clock_time, then `rag_find_text` on Olli_Remembers for `About: <YYYY-MM-DD>` for
  today, tomorrow and the day after, plus `rag_search` on Notes; falls back to `rag_search` on Olli_Remembers if the new call
  or the date is unavailable. Window is three days on purpose (each day is a tool call; subcon allows 4 per reply).
- Tested: the real handler against a scratch database with 300 fake reminders plus a dentist note and a plain fact -
  exact date finds exactly the one dentist note; case-insensitive; month prefix hits the 25 cap and says 25 of 25; the
  whole-collection match says "301 ... showing 25. NOT ALL ARE SHOWN"; unknown collection, missing argument, newline,
  and no-match are clear errors/messages. NOT tested: through the live olli link, or a real subcon cycle with the model
  actually choosing these calls (the model has been unreliable at multi-call tasks before) - needs a live run.
- Known limits: only today..+2 days are looked up (an overdue or far-off reminder is not surfaced); a reminder whose
  `About:` date was dropped by the date check (see 2026-11-04) has no date to find; subcon still only speaks when asked.
- To use it: rebuild + reinstall + restart BOTH `rag_tool` and `subcon`. Olli itself is unchanged.

- Live test of `rag_find_text` on the claude profile (2026-11-06, olli + rag_tool + subcon, 71 fake reminders incl. a dentist
  note and a dry-cleaning note dated tomorrow and a plumber note dated today, plus near-miss dates and plain facts):
  - First run FAILED: subcon only lets its model use tools on a hard-coded read-only list (`is_read_only_tool()`,
    tools/subcon/reasoner.cpp), and `rag_find_text` was not on it ("withheld (not read-only)" in subcon_log.txt), so the model
    never saw it - and still reported "no time-sensitive reminders" after calling only the clock (a false all-clear; the clock
    call made the cycle count as having used a tool). A unit test of the handler could not have caught this.
  - Fix: `"rag_find_text"` added to that list (read-only call). Any NEW remote read-only tool subcon should use needs adding there too.
  - Second run PASSED: clock -> `rag_find_text` "About: 2026-11-06" (plumber) -> `rag_find_text` "About: 2026-11-07" (dentist +
    dry cleaning); finding "worth telling" listed all three, nothing from the near-miss dates, facts or fillers.
  - Model gaps seen, wording NOT changed on a single run: it skipped the third day (2026-11-08) and the Notes `rag_search`, yet
    the finding still said Notes had no urgent deadlines (an unchecked claim). If it recurs, tighten the notes `how_to`.
  - The claude profile still holds the fake reminders and an `Olli_Remembers` collection; its subcon state was restored.

## 2026-11-06 - subcon tasks moved from code to an editable file (`<profile>/subcon/tasks.json`)

- Asked for by the user (the tasks were hard-coded in `subcon_task_defs()`). Decisions agreed first: JSON file in the
  profile's subcon folder; read at start only (restart to pick up edits - re-reading each cycle is a possible later step);
  a mistake in the file logs a `PROBLEM in tasks.json: ...` line, keeps the saved tasks and changes/retires nothing.
- Code: `subcon_tasks.h` - old `subcon_task_defs()` renamed `subcon_builtin_task_defs()` (now only the seed), new
  `subcon_parse_task_defs()` (strict, names the task and field), `to_json(SUBCON_TASK_DEF)`, and
  `subcon_find_task_def()` / `subcon_missing_tools()` now take the definition list as a parameter.
  `subcon_store.cpp/.hpp` - new `subcon_load_task_defs()` (seeds the file on first start, never overwrites it) and
  `subcon_load_todo_items()` takes the list (nullptr = file unusable: keep saved tasks, retire nothing; built-ins stand in only
  if nothing was saved). `reasoner.cpp/.hpp` - `load_state()` loads the file and keeps `task_defs` for the required_tools lookup.
- Effect to know about: editing the built-in list in code no longer changes a profile that already has a tasks.json (the
  file wins). To pick up a new built-in task you must copy it into that profile's file by hand (or delete the file to be re-seeded
  from the built-ins - saved history is kept, merged by key).
- Tested: loader against a scratch folder - seed on first start; round trip incl. required_tools and a long how_to; edited file
  (reworded task keeps history, new task starts fresh, 4 dropped tasks archived); 9 bad-file cases (not JSON, not an array, empty
  array, missing key, duplicate key, number as text, negative gap, empty description, required_tools not a list) all refused with
  the saved tasks and todo_items.json untouched; bad file + nothing saved -> built-ins. Real `./subcon --dir <scratch>` start
  created tasks.json with the 5 tasks. NOT yet run against a real profile with the live model (no behaviour change expected:
  the same task data reaches the reasoner).
- Install: rebuild + reinstall + restart subcon. On ron's first start it will write `olli_files_ron/subcon/tasks.json` from the
  built-ins (including the 2026-11-06 notes wording).

## 2026-11-06 - `list_subcon_tasks` (read-only): olli can say what subcon is watching

- New third subcon tool, answered in code like `count_subcon_notes`: `SUBCON_REASONER::describe_tasks(task_query)`
  (reasoner.cpp/.hpp), registered and dispatched in subcon.cpp. No argument = every task (label, name, description, cap and minimum
  gap, runs used this period, last checked, "can run now / again in N", or WAITING for a tool that isn't connected). `task` = one
  task by name or label, plus its last three results (finding cut to 300 bytes, noteworthy or not). Unknown task -> a message that
  lists the names; a non-text `task` is treated as no argument. Result carries a special_instruction so olli relays it in its own voice.
- Decisions: read-only (editing stays in tasks.json so a model can't rewrite subcon by accident); the `how_to` prompt text is left out.
  The main loop is single-threaded (select), same as count_notes, so no locking was needed.
- Tested through the real wire protocol: a fake olli (python, scratchpad) connected to a real `./subcon` on scratch ports against a copy
  of ron's todo_items.json: registered 3 tools; list, one task by label and by name, unknown name and a number argument all answered
  sensibly; "WAITING for ... rag_search" showed correctly because no tools were connected in the test. NOT tested with the real
  model deciding to call it from a user question.
- Install: rebuild + reinstall + restart subcon (olli itself unchanged).

## 2026-11-07 - AI backends: `ai_root` + `ollama_system` + `gemini_system`, chosen by `ai_backend`

- `olla.h/.cpp` split. `ai_systems.h` = shared types; `ai_root` = all shared state/logic plus the head and tail of `send()`;
  `ollama_system` and `gemini_system` provide only `backend_generate()`, `make_sibling()` (and Ollama's `unload_model()`).
  `make_ai_system()` (ai_factory.cpp) picks one from the profile's `ai_backend` ("ollama" default, or "gemini"). Sidetrack's
  instance is now a `unique_ptr` made with `make_sibling()` (so ~50 `SIDETRACK_CHAT_INSTANCE.` became `->`); background task
  instances follow their parent's backend. Full write-up, setup and how to add another backend: [`AI_BACKENDS.md`](AI_BACKENDS.md).
- The Ollama code was moved, not changed: every line of the old `olla.cpp` is still present in `ai_root.cpp` + `ollama_system.cpp`
  (compared mechanically), and the `claude` profile was run live on both backends. `ron` has been run on Gemini.
- **Open: second-guess loops on Gemini lite** (23 of 43 reviews flagged, follow-up calls `get_clock_time`, each re-triggers a
  review up to the chain limit, burning the 15 req/min free quota; see AI_BACKENDS.md). Left as is on purpose.
- **Done 2026-11-08: stale comments and shared names.** Comment pointers to olla.cpp/olla.h now point at ai_root.h/.cpp,
  ai_systems.h or ollama_system.cpp as appropriate (historical "moved from olla.h" notes kept on purpose). Renamed
  `OLLAMA_SYSTEM_PROPERTIES` -> `AI_PROPERTIES`, `ollama_system_status` -> `ai_status`, `OLLAMA_OPENING` -> `AI_OPENING`.
  Older TODO entries keep the old names as history.
- **Open: Ollama-only settings** (`host`, `port`, `num_ctx`, `keep_alive_seconds`, `repeat_penalty`) sit in the shared PROPS and
  are ignored by Gemini. The unused `fallback_model` option from the olli_gemi experiment was dropped.
- Not done / not tested: switching backend while running (design leaves room: the seam is `backend_generate()`); a task-runner or
  delegation script on Ollama after the split; interrupting mid-reply and long-history consolidation on Gemini.
- Install: rebuild + reinstall + restart olli. Profiles without `ai_backend` stay on Ollama.

## 2026-11-08 - "About the user" history slot (-2)

- New reserved slot: any negative `consolidation_level` is protected (consolidation, context clear and the persistence check all
  already skipped `< 0`); the level now also fixes the position (`ai_root::set_protected_slot(level, message)`: -1 = entry 0,
  -2 = entry 1, -3 = entry 2; replace if the entry already has that level, else insert). `ai_root::open()` now checks for exactly
  `-1` when deciding whether the persona is missing, so a loaded -2 can't hide a missing persona.
- Source: `<profile>/collection/about_the_user.txt`, hand-written plain English, created empty by `SIDETRACK_CLASS::create()`. After 5 idle
  minutes (`IDLE_WAIT_TIME_FOR_ABOUT_USER`, `sidetrack.h`) `run_about_user()` has its OWN chat instance (`ABOUT_USER_CHAT`, own
  private COMMS, no tools, nothing streamed) condense it into one paragraph and installs "What is known about the user, in case
  it helps:" + paragraph as slot -2, then `save_history()`. Not sent, not spoken, not in the chat log; it is in `history.json`.
- Own instance on purpose: sharing `SIDETRACK_CHAT_INSTANCE` would have needed gating against consolidation (blocking send) and
  second-guess. Any history change during generation aborts and discards it (`stop()`, wait for the thread, restart the timer).
- Two things an insert would otherwise break, both handled in `run_about_user()`: it makes history one longer, which the
  consolidation/context-clear idle reset (check()'s baseline, refreshed at the end of each tick) and second-guess's own
  `SECOND_GUESS_PREVIOUS_HISTORY_SIZE` both read as activity (the latter would re-review the last reply). The function refreshes
  its own and second-guess's baselines. It must stay called above the baseline update at the end of `check()`.
- `shutdown()` also calls `request_exit()` on `ABOUT_USER_CHAT` (same joinable-thread SIGABRT as 2026-09-22).
- Tested live on the scratch `claude` profile, Ollama, with the idle wait temporarily 20 s (restored): installs at index 1 with level
  -2; a second pass replaces it (no duplicate); re-arms after activity; a message sent 41 ms after generation started was logged
  as "activity during generation - discarding" 20 ms later and nothing was installed; second-guess did not re-fire on the insert;
  no crashes. Then, with the real 5-minute constant, on the `gemi` profile (Gemini lite): the paragraph was generated 5:00 after startup,
  installed at index 1, and a question afterwards ("favorite color and dog's name?") was answered correctly from it.
- Ideas for later: slot -3 (plan/goal); regenerate from the current chat as well as the file; a way for Olli to add to the file.
- Install: rebuild + reinstall + restart olli.

## 2026-11-09 - Overnight "unresponsive" investigation (ron) + second-guess fix

- What it turned out to be, in order of evidence: (1) the PC's own Wi-Fi dropped off the router (23:18:05-~23:20:40 and again 02:47-02:49;
  Intel 8260, NetworkManager's default `wifi.powersave = 3`). The Hue call timed out (`CURL failed: Timeout`) and presence read "away"
  then "near", firing leaving-home/welcome-home. Power save is now off (`iwconfig` live + `nmcli connection modify Cats
  802-11-wireless.powersave 2`); NOT yet confirmed that it stops the drops. (2) Presence treated the PC's own outage as the phone leaving:
  fixed in `tools/presence` (d0186f9, `host_network_is_down()`). (3) A voice command that "wasn't heard" never reached olli - a
  discarded phrase (no wake word) leaves no trace; cause unknown, see Open.
- Fixed: `run_second_guess()` started a review 2 s after a tool-call-only assistant turn while the tool was still running, so the
  review held Ollama's single slot and the real reply waited behind it. It now ignores an assistant message that carries
  `tool_calls`; the review starts off the final reply instead. Only matters for REMOTE tools (their wait doesn't block the main loop);
  a built-in tool blocks the main thread for its whole run, so check() never saw the tool-call turn. Tested on the scratch `claude`
  profile with a throwaway 3.5 s remote tool: old build "review started" +2.05 s after the tool-call turn, 1.5 s BEFORE the tool result,
  tool-result-to-reply 26 s; new build review started 2 s after the final reply, tool-result-to-reply 14.6 s. A plain no-tool turn
  is still reviewed 2 s after the reply.
- Open: log discarded (non-wake-word) phrases, or run `ron` with `VOCA_DEBUG=1`, to see what whisper actually heard on a miss
  (bare wake words accepted: "olli"/"ollie" only; "hey ol..." loose). Open: Ollama has one slot (`-np 1`) and every switch between
  the chat, second-guess, subcon and task-runner prompts re-reads the whole ~5000-token prompt (`cached n_tokens = 5`), ~12-15 s per
  call. Open: whether Wi-Fi power-save off stopped the drops (look for `beacon-loss` / `ssid-not-found` in `journalctl`).
- Note: starting `presence` always reads the person as arriving and fires their welcome-home action once.
- Install: rebuild + reinstall + restart olli.

## 2026-11-12 - about_the_user.txt moved into collection/For_Olli/

- The notes file for history slot -2 now lives at `<profile>/collection/For_Olli/about_the_user.txt` (was `collection/about_the_user.txt`),
  so the folder can hold other things meant for Olli. `SIDETRACK_CLASS::create()` makes the folder and an empty file if missing;
  `run_about_user()` reads from there. No fallback to the old location: an existing file has to be moved by hand (a missing file just
  means "nothing to summarize" - the current slot -2 is left alone). Still under `collection/`, so still indexed for RAG.
- Install: rebuild + reinstall + restart olli, and move the existing file first (`ron`, `claude`).

## 2026-11-12 - quick_note tool (Olli_Quick_Notes)

- New internal tool `quick_note` (`TOOL_QUICK_NOTE`, tools.h/.cpp, registered in `populate_default_tools()`, ai_root.cpp): saves exactly what the
  user says plus a code-stamped time as one small file in `<profile>/collection/Olli_Quick_Notes/` ("make a quick note that the pin code is
  2416"). No title, context or about-date. Separate tool from `remember_note` (left untouched) so the model never has to choose a collection.
- The file writing is a small free function, `save_simple_note(dir, collection_name, kind_label, text, max_characters)`, in tools.cpp, written to be
  reused by a future journal-entry tool. `remember_note`'s own `save_note()` was NOT moved onto it (kept scope to the new tool); doing that later is
  an easy follow-up.
- Tested live on the scratch `claude` profile (Ollama): "Make a fast note, I had a good time today", "Make a quick note that the pin code is 2416.",
  "Jot down that I need to buy milk." and "Note down that the garage code is 1234." all called `quick_note` with the bare text; "Remember that my
  dentist appointment is next Tuesday at 3pm." still called `remember_note` (with the right about_date); a plain statement ("The sky was really
  blue today.") saved nothing. Test notes removed afterwards. No stray notes from second-guess in these runs.
- Open: "note down" is also in `remember_note`'s description - it went to `quick_note` here, but the two descriptions overlap a little; watch real use.
  Second-guess could in principle save a stray note, same as `remember_note` (2026-11-04). Subcon's notes task does not search `Olli_Quick_Notes`.
- Install: rebuild + reinstall + restart olli, then create the `Olli_Quick_Notes` collection in `rag_admin` so the notes become searchable.

## 2026-11-18 - quick_note: long pasted notes were saved as just a title

- Found in ron's debug log (Nov 13): "make a note from the following text: <4,000 characters>" called `quick_note` with only the heading ("Space and gravity",
  "Light and sensors", "OLED"). Cause: Ollama's `repeat_penalty` (1.3, shared PROPS) makes the model avoid repeating tokens it just read, so it cannot copy a long
  paste. Direct probes against qwen3:8b with the real persona and tool definitions: 4,225-character paste, old wording -> 205-2,344 characters saved; new wording ->
  2,309-3,300; new wording with repeat_penalty 1.0 -> 4,186 (all, 4/4). A 1,706-character paste: old wording 113, new wording 1,706 (5/5).
- Fixed in `TOOL_QUICK_NOTE` only: clearer description (the text must be the complete paste, never a title or summary) and a small code safety net in
  `handle_tool()` - if the start of the model's text is found in the user's latest message and the message goes on for clearly more than the model passed
  (more than text + 25% + 100 characters), the user's whole text from that point is saved instead and the tool result says so. Tested live on the scratch
  `claude` profile: the 4,186-character paste was saved whole (byte-identical to what was pasted); "Make a quick note that the pin code is 2416. Also what is two
  plus two?" saved only "the pin code is 2416". `remember_note` has the same weakness for a long text and was NOT changed.
- Not fixed (found while testing, left alone): (1) `ai_root::send()` (ai_root.cpp ~283) runs every user message through `filter_non_printable()`, which turns every
  non-ASCII BYTE into a '.', so a bullet, an em dash or "cafe" with an accent arrive as "...", ".." etc. - this is why the pasted notes showed "..." where the
  bullets were. (2) The model's wording could not stop it saving a topic when the user's message ends at "the following note about X:" with no text yet (5 of 6
  runs still saved the topic); only a code check would. (3) The 4,222-character paste at 05:18 on Nov 13 got no reply at all; not investigated.
- Install: rebuild + reinstall + restart olli.

### 2026-11-18 (later) - the two small items fixed, and the real cause of the lost long-paste reply

- Fixed: (1) `filter_non_printable()` (stringthings.cpp, its only caller is `ai_root::send()`) now keeps well-formed multi-byte UTF-8 (bullets, accents, em dashes,
  curly quotes) and only turns stray/invalid/overlong bytes into '.', so the text stays valid UTF-8 for the JSON history dump. Tested live: "bullet • here, accent
  café, dash — end" arrives intact; a bad byte and a cut-off sequence become '.' with no crash and a valid history.json. (2) `quick_note` refuses a message that
  ends at a colon with no text after it ("save the following note about X:") - nothing is saved and the model asks for the text (tested live).
- FOUND, NOT FIXED (core, `ollama_system::backend_generate()` streaming callback, ollama_system.cpp ~160-231): the callback runs `json::parse()` on each chunk httplib
  hands it, assuming one complete JSON line per call, and a blanket `catch (...) {}` swallows any failure. A streamed line over ~4,090 bytes arrives as TWO callbacks
  (replayed with olli's own httplib 0.34.0 against Ollama: one 4,462-byte tool-call line came in as 4,090 + 372 bytes, both "failed to parse"; a 2,650-byte one parsed
  fine), so the model's tool call - or any long streamed line - is silently dropped and olli shows an empty reply with no error. This is why a long paste that the model
  copies in full gets NO reply (Nov 13 05:18; reproduced live twice on the scratch profile with the real bulleted note), while a paste the model cuts short works. With
  thinking on the model copies the paste fully (4,131 of 4,131 characters, 3/3), which is exactly what trips it. Fix would be a small line buffer in that callback
  (append data, process complete '\n'-terminated lines, keep the remainder).
- FIXED (same day, user's go-ahead): `backend_generate()`'s streaming callback now keeps a `line_buffer`, and parses each complete '\n'-terminated line once, whole (17 added
  lines in ollama_system.cpp; the parsing body is unchanged). Tested live on the scratch `claude` profile: a normal turn works, and the real 4,126-character bulleted
  paste, which got NO reply twice before, now gets its `quick_note` call and is saved byte-identical with all 30 bullets. Still silent on a line that genuinely fails to
  parse (the blanket `catch (...) {}` is unchanged) - a log line there would make the next odd failure findable.

## 2026-11-18 (evening) - tool-turn latency: director's note as a "user" message; `[Tool]` notices in the system box

- Found: after a tool call, the follow-up reply took 20-25 s. `integrate_tool_result()` sent the `[DIRECTOR_NOTE]` as role "system"; qwen3's chat template moves every
  system message to the top of the prompt, so Ollama's prefix cache missed and the whole conversation was re-read. Sent as role "user" it stays at the end: ~1.2 s
  measured (same model, same conversation, ~400 tok/s prompt reading vs ~25 tok/s generation on the GTX 1070). User confirmed it is much faster on the real profile.
- Changed in `ai_root.cpp` (`integrate_tool_result()`, `send()`): note sent as "user"; wording now "hold this raw data, first finish any step the user's request still
  has (call the next tool, do not speak), only then answer in persona, answer just what was asked"; ending changed from "Begin speaking now:" to "Respond now:" (the
  old ending made the model stop after one tool call, so "search then save a note" failed). The tool-call counter reset skips `[DIRECTOR_NOTE]` messages.
- The label change broke four places that find "the newest user message", all fixed with one helper `last_real_user_message()` / `is_director_note()` (ai_root.h):
  `remember_note` date check and `quick_note` colon check (tools.cpp), second-guess chain counter and turn copy (sidetrack.cpp). Consolidation (sidetrack.cpp) now skips
  every `[DIRECTOR_NOTE]` message whatever its role.
- Tested live on the scratch `claude` profile: "search then save a quick note" chains 3/3; follow-up reply ~1.2 s instead of 20-25 s.
- Added `[Tool] name (arg=value, ...)` lines to the system message box for EVERY tool call, local and remote (`tool_call_box_line()` + one `add_to` in
  `dispatch_tool_call()`, tools.cpp). Values cut at 60 bytes, whole args at 200, UTF-8-safe. Verified live (count_subcon_notes, quick_note with accents, web_search).
  Quirk: `run_automation_task` / `consult_expert` write their own box line with `.set()` right after, which can replace ours.
- NOT fixed (found, left alone): (1) the post-tool `send()` still runs on the main thread, so the reply arrives as one lump and the `[Tool]` line can appear at the
  same moment as the reply (non-blocking queue + thread discussed, not approved; user will study the code first). (2) The second-guess turn copy starts AFTER the
  user's message, so the review never sees the question although the comment says "and including" (pre-existing). (3) `repeat_penalty` 1.3 makes the model garble copied
  URLs/long text. (4) Follow-ups after a failed/empty tool result get answered from model memory (wrong facts). (5) A second-guess review can think 45-150 s on the
  single Ollama slot and delay the next typed message (not checked on the old build). (6) `quick_note` file-name slug strips accented letters ("the-caf-s-r-sum...").
- PINNED idea, not started: a smarter note save tool (title as file name, quick vs detailed, `from` = last reply / last tool result / user's words so code copies the
  text instead of the model retyping it, later an olli-driven file editor). Reminders (`remember_note`) stay a separate tool.
- Install: rebuild + reinstall + restart olli (the installed copy at the time of writing was still the Nov 12 build).

## 2026-11-19 - crash: `strip_html_tags()` overflowed the stack on a big web page (ron, 01:46)

- Symptom: olli died mid-turn ("let me pull up tonight's low temp details... One sec."), supervisor restarted it, crash_log.txt got a bare "signal 11" line with NO
  backtrace. A core dump existed (/var/lib/apport/coredump, readable by the user): `gdb -batch -ex "thread 1" -ex "bt -25" ~/olli/olli <core>` showed 190,203 frames,
  almost all `std::__detail::_Executor::_M_dfs`, called from `TOOL_WEB_SEARCH::strip_html_tags` <- `fetch_url_content` (a weather.com hour-by-hour page) <-
  `fetch_website_content`, on the main thread (via the second-guess review's tool handling).
- Cause: libstdc++'s `std::regex` matches recursively, one stack frame per character, and `<script[\s\S]*?>[\s\S]*?<\/script>` walks every character of a script block. A
  real page with a large inline script blew the 8 MB main stack. Reproduced standalone: old code segfaults on a 3 MB script block.
- Fixed (`strip_html_tags()` only, tools.cpp): rewritten as one linear pass, no regex. Same result as before on well-formed HTML (3,027 randomized cases, 0 differences);
  only broken markup such as `<b<script>` can differ. A 55 MB page strips in ~120 ms. Built, NOT installed, NOT run live (ron was in use); NOT committed.
- Not fixed (found): the crash handler printed no backtrace for this crash because a stack overflow leaves no stack to run the handler on (needs `sigaltstack` +
  `SA_ONSTACK` on the SIGSEGV handler; none exists in source/). The TTS text filter in stringthings.cpp (~140-220) also uses `std::regex` (including a lazy `[\s\S]*?` code-block pattern), but only on the model's own reply text, so it is unlikely to reach the same depth; not changed.

## 2026-11-19 (later) - `fetch_website_content` locked down (it used to read any URL the model gave it)

- Reviewed the built-in web tools (`TOOL_WEB_SEARCH`, tools.cpp; web_search goes to serpapi.com, fetch reads any URL). Found: the model chooses the fetch URL (and a page or
  search result can steer it), and `curl_get()` set no limits. Demonstrated with the real `curl_get` text in a harness: the old path read `file:///etc/hostname`, and fetched
  pages from 127.0.0.1 / localhost / `127.1` / `2130706433` (where Ollama, olli's web port and the other tools listen). A LAN address (router, Hue bridge) was equally reachable. No
  size cap, unlimited redirects.
- Fixed (`curl_get()` got a `lock_down` parameter, default false so web_search is unchanged; `fetch_url_content()` passes true; tools.h declaration; a lock-down block above
  `curl_get()` in tools.cpp): http/https only (also for redirects); refuses any non-public address, checked on the address curl is about to connect to (private/loopback/
  link-local/CGNAT/multicast/IPv6 local, plus IPv4 hidden in IPv6) - same rules as tools/subcon/internal_tools.cpp; max 5 redirects; keeps at most 2 MB of a page.
- Tested (harness with the exact code text, not the running program - `ron` was in use): file://, ftp://, 127.0.0.1, localhost, ::1, 127.1, 2130706433, 192.168.1.1,
  169.254.169.254 all refused with "that address is on a private or local network"; example.com (http + https) and weather.com (471 KB) fetch fine; a 10 MB file stops at exactly
  2,097,152 bytes; 3 redirects work, 9 stop at 5. Then run inside the real build on the scratch `claude` profile (ron was off): fetch of http://127.0.0.1:11434/ was refused and the model explained why; https://example.com came back and was summarised; the `[Tool]` box line showed for both. The file:// request was declined by the model on its own before any tool call, so that case is only covered by the harness. Installed copy is still the old build.
- Also: `chmod 600` on every profile's `settings.json` (and `.bak`) - it holds the serpapi key and was readable by other users. `Settings::save_settings()` rewrites in place, so the mode stays.
- Not changed (found): (1) a 404/500 page is still returned as if it were the page (subcon's copy fails on HTTP errors); (2) subcon's own copy has no redirect cap; (3) the page text is
  still handed to the model as-is, so a page can still try to instruct it (prompt injection) - the lock-down only limits where it can read from; (4) web_search for weather stays a
  poor source - a weather-API tool (NWS api.weather.gov or Open-Meteo) and RSS news are the proposed next steps.

## 2026-11-19 (later still) - `get_weather` and `get_news` (internal tools, new files tools_info.h / tools_info.cpp)

- Why: weather and news went through `web_search` (serpapi: 3 snippets) and sometimes `fetch_website_content` on a script-heavy page, so answers were vague and contradictory. User's plan
  (discussed 2026-11-19): four internal tools for now - weather, news, web search, web fetch - and later ONE remote program holding all of them, once the remote-tool protocol can carry
  links (today only an internal tool can show the clickable source links; `tools/PROTOCOL.md` has no field for them). The new tools are self-contained for that reason.
- Choices (user's): weather = Open-Meteo (free, no key, looks up place names, worldwide); news = NPR + BBC RSS feeds.
- `get_weather(location?)`: geocoding request + forecast request; text = now, every 3 h for 24 h, lowest/highest in the next 24 h, 5 daily rows. Default place `home_location` from
  `<profile>/info_settings.json` (written with defaults at startup; default is "Eunice, Louisiana"). "current"/"here"/"home"/etc. in `location` mean home (found live: the model sent
  `location=current`, which Open-Meteo looked up as a town of that name and returned 78 F instead of 57 F). `get_news(feed?, count?)`: RSS 2.0 parser written by hand (CDATA, entities,
  HTML in descriptions, no regex), 6 feeds by name, story links shown as links like web_search's, 10-minute cache for both.
- Changed in existing code (small): `TOOL_WEB_SEARCH::curl_get()` is now `static` and public (tools.h) so the new tools reuse the locked-down request instead of a third copy; two lines in
  `populate_default_tools()` (ai_root.cpp); `tools_info.cpp` added to source/CMakeLists.txt. TOOLS.md has the new rows and a section.
- Tested: pure parsing/formatting code against real NPR/BBC feeds and real Open-Meteo JSON, with ASan+UBSan, 50+ checks, and ~2,800 truncated/garbage inputs (no crash). Live on the scratch
  `claude` profile with the real build: "weather right now" / "tonight's low" / "rain tomorrow" -> `get_weather` with the right numbers (58 F, low 54 F, 8% = Open-Meteo's own); "weather in
  Houston, Texas" -> that place; "what's in the news" -> `get_news(top)`; "three world news stories" -> `get_news(world, 3)`. Each call showed its `[Tool]` line in the system box.
- Not done / known: the model sometimes still answers from its own memory instead of calling a tool (not seen in the 7 live questions); `web_search`'s own description does not say "use
  get_weather/get_news instead" (only the new tools' descriptions do); weather in the first 24 h table is in the place's local time (shown); RSS only, no Atom; both tools block the main
  thread for up to ~8 s (16 s with the one timeout retry) if a service is slow; the model sometimes writes "partly cloudy" when the data says "overcast" (its wording, not ours).
- Not installed (installed `~/olli/olli` is still the Nov 12 build); NOT committed. The `ron` profile gets its own `info_settings.json` the first time the new build starts - edit
  `home_location` there if "Eunice, Louisiana" is not right.

## 2026-11-19 (night) - crash handler: stack overflows now leave a backtrace (main thread)

- Why: the strip_html_tags overflow (entry above) wrote only the supervisor's bare "signal 11" line - a stack overflow leaves no stack for the crash handler to run on, and even with one,
  the 64 innermost frames of a runaway recursion are all the same function and never show who started it.
- Changed (main.cpp, the crash-handler block only): (1) the handler runs on its own 256 KB alternate stack (`sigaltstack` in `install_crash_handler()`, handlers registered with
  `sigaction(... SA_ONSTACK)` instead of `std::signal`); (2) the whole stack is captured (static buffer, 300,000 frames) and written as the innermost 40 + "N frames left out (deep recursion
  or stack overflow)" + the outermost 40 - the outermost frames are what named `fetch_website_content` in today's core dump. A crash with 80 frames or fewer prints in full, as before.
  The re-raise with the default disposition (the supervisor's "terminated by signal N" line) is unchanged.
- Tested with the exact handler code in a harness: runaway recursion on the main thread -> full backtrace with 74,757 frames elided and the outer callers (`who_started_the_recursion`,
  `call_from_chain`, `main`) listed; a null-pointer write and `abort()` -> normal short backtraces; exit statuses 139/134 as before. Built into olli; not run inside olli itself.
- NOT fixed: `sigaltstack` is per thread, so only the main thread (where today's overflow happened) is covered. An overflow on any other thread (chat_thread, tool_worker, io_worker,
  voice threads, the web server) still leaves no backtrace (tested: 0 bytes). Covering them means one call at the start of each thread - about 10 places (ai_root.cpp, io_worker.cpp,
  sidetrack.cpp, tools.cpp, tools_task_script.cpp, web_server.cpp, tool_worker.cpp, Voca) - not done, since it touches many files. Two threads crashing at the same instant share one frame buffer.
- Not installed, not committed.

## 2026-11-19 (night, later) - fetch: HTTP error pages are failures; web_search points to the new tools

- `fetch_website_content` used to return a 404/500 page as if it were the article (found in the 2026-11-19 web-tool review). `curl_get()` got a separate `fail_on_http_error` parameter
  (default false); only `fetch_url_content()` passes true, so a 4xx/5xx now fails with "the website answered with an error (HTTP 404), so there is no page to read there." Kept separate
  from `lock_down` on purpose: `get_weather` and `get_news` also use `lock_down` and need the body of an error answer (Open-Meteo puts its reason there).
- `web_search`'s description now ends "For weather use get_weather, and for the latest news headlines use get_news - not this." (not testable directly; get_weather was still chosen for
  "what's the weather like right now?" in the live run).
- Tested: the real `curl_get` text against httpbin and example.com (404 and 500 fail with the flag, return the body without it, normal pages and the private-address refusal unchanged);
  live on the scratch `claude` profile: a fetch of https://httpbin.org/status/404 -> the model told the user the site answered with HTTP 404. The earlier question "read
  example.com/this-page-does-not-exist-xyz" was answered by the model without calling the tool, so it was not a usable test.
- Still open: a fetch whose answer is slow can land after the next typed question (seen once in the test run: the example.com result arrived during the following question) - the
  known single-Ollama-slot / blocking post-tool-reply behaviour, not new. Not installed, not committed.

## 2026-11-20 - get_weather / get_news request timeout 8 s -> 4 s

- Why: on 2026-11-19 at 07:20-07:25 (ron) three `get_weather` calls all failed with "Operation timed out after 8000 ms with 0 bytes received" while the Hue lights (LAN) still worked, so a
  short internet/wifi outage, not a tool bug (Open-Meteo answered in 0.2-0.6 s right after and the next evening). Each failed call froze olli's main thread for ~16 s (`curl_get` tries a
  timed-out request twice, 8 s each); the user's one question plus the second-guess pass's two repeats cost ~50 s of frozen olli.
- Changed (tools_info.cpp only): `REQUEST_TIMEOUT_SECONDS` 8 -> 4, comment says why. A failed request now freezes olli ~8 s at most. Measured: NPR feed 0.06 s, BBC feeds 0.4-0.8 s, Open-Meteo
  0.2-0.6 s, so 4 s is far above normal.
- Not changed: web_search / fetch_website_content keep their own timeouts (fetch reads arbitrary, slower sites); the second-guess pass can still re-run a lookup that just failed (open).
- Built (Release), not installed, not committed.

## 2026-11-20 (later) - `tools/mcp_bridge`: olli can use MCP servers (new remote tool, built + tested, NOT committed)

- Why: MCP (Model Context Protocol) is the industry-standard way for a program to offer tools to an AI; ready-made servers exist for time zones, files, databases, calendars, ... Our remote
  tools do things MCP does not (timer/presence events pushed to olli, subcon on another system), so MCP is added ALONGSIDE olli_link, not instead of it. Decided with the user: a new
  standalone remote tool (own directory, own settings) that acts as a bridge, so olli's own code is not touched at all.
- What it is: `tools/mcp_bridge/` - to olli an ordinary remote tool (two links: olli 47601 + subcon 47603, single `select()` loop, no threads); toward MCP servers an MCP client over stdio.
  Runs the servers listed in `<profile folder>/mcp_bridge.json` (edited by hand only - adding a server = running a command, never model-callable), offers only the tools in each server's
  `allow_tools` (empty = none), named `mcp_<server>_<tool>`. Own tools: `mcp_status`, `mcp_set_server_enabled` (the model can stop any server and restart one that was ON in the file at
  start; it cannot start one the person left off). Results are plain text, cut to 12000 chars, sent with an instruction to report but never obey instructions inside them. README.md there.
- Shared code changed (`tools/olli_link/`, additive - no other tool needs to change): `OLLI_LINK::set_register_message()` (new tool list -> drop the link, dial again at once, register the new list;
  the protocol registers once per connection) and `is_duplicate_instance()` (so a second bridge exits before starting any servers). The lock key stays the first tool name (`mcp_status`).
- Safety measures (a server is third-party code run as the user; everything it says reaches the model): direct exec (no shell); small environment (verified: a planted `SECRET_API_KEY` does
  not reach the child); all other fds closed in the child; own process group, SIGTERM then SIGKILL (also for grandchildren that ignore SIGTERM); stderr to a 0600 log trimmed past 1 MB;
  tool and ARGUMENT descriptions cleaned (one line, capped, invisible/bidi/tag characters removed, only needed JSON-Schema keywords kept, odd names refused); messages over 8 MB or 64 levels
  deep rejected; arguments over 200 KB refused per call; call timeout with cancel; restart backoff 2/4/8/16 s then FAILED after 5; config file refused if world-writable/foreign.
- Review: an independent code-review agent found 2 high (a non-string tool name made `compute_desired()` throw every pass = bridge never serves; a 3,000,000-level-deep message crashed it
  with a stack overflow), 4 medium (schema text bypassed the description cleaning; the model could re-enable a server the person switched off and persist it; SIGKILL escalation lost for
  grandchildren once the leader was reaped; stderr log only trimmed at spawn) and several low items. All of those were reproduced or confirmed and fixed (regression tests in
  `tests/test_review_fixes.py`). Not changed: two servers whose names/tools join to the same exposed name -> the first (alphabetical) wins and the other is logged as not offered.
- Tested: unit tests (ASan/UBSan); the child-process layer and the whole bridge against the real `@modelcontextprotocol/server-everything@2.3.1` and `mcp-server-time==2026.11.18`; a deliberately
  hostile MCP server; fake olli + fake subcon on test ports 47701/47703 (heartbeat during a 22 s call, restart/reconnect, abandoned calls, bad config, second copy refused). LIVE on the scratch
  `claude` profile with the real model: "what time is it in Tokyo?" -> `mcp_time_get_current_time`, correct answer; echo tool; `mcp_status` described the servers. See `tools/mcp_bridge/tests/`.
- NOT done / open:
  - Not committed, not installed; not run on ron.
  - Second live round on the `claude` profile (same day): 19 MCP tools offered at once (all of `server-everything` + `mcp-server-time`, plus the 2 management tools and olli's own) - the model picked the right
    tool 5/5 (London time, a sum, echo, the env tool, `mcp_status`), so ~20 tools is fine on qwen3:8b (more not tried). The REAL subcon tool (pinned `--profile claude --no-think-cycle`) registered the bridge's
    tools on its link. olli killed and restarted with bridge + subcon left up: the bridge reconnected and re-registered in ~6 s and the next questions (Tokyo, Sydney) were answered correctly via MCP in 0.0 s.
    A planted `SECRET_API_KEY`/`GEMINI_API_KEY` in the bridge's environment was NOT visible to the MCP server (it saw HOME/PATH/locale + npm's own variables only). Added one log line per finished call
    ("[time] mcp_time_get_current_time answered in 0.0 s (olli)") so a person watching the bridge sees activity.
  - Text only: MCP images / resource links / structured data are flattened to text. Needs the remote-tool protocol to carry them (same gap as the web-tools-as-a-remote-program plan).
  - stdio servers only (no HTTP MCP servers); no push from MCP servers to olli (MCP has no standard "tell the user now"); MCP resources and prompts ignored; no live reload of the config.
  - If the bridge is SIGKILLed or crashes, a server's grandchildren (node behind npx) can outlive it (only the direct child gets PR_SET_PDEATHSIG).
  - A model with many MCP tools behaves worse - hence the allow-list default of "none"; 19 worked (see above), the limit on qwen3:8b was not found.
  - Started by hand like the other tools; nothing in start_session.sh yet.

## 2026-11-20 (night) - olli silently drops a reply when the model calls a tool that is no longer registered (found testing mcp_bridge on ron; NOT fixed)

- Symptom (ron, 02:44): with the bridge stopped, "What time is it in Tokyo?" got NO reply - no text, no `[Tool]` line, no debug-log entry, no history entry, GPU idle. The next message ("you there?") worked normally and the
  model then claimed "the MCP server's tools are back online" (invented from the earlier "turn it back on" exchange); second guess flagged it twice and finished after ~3 min.
- Root cause (reproduced 3 times on the `claude` profile with a scratch build that logged the raw Ollama stream): the history is full of calls to `mcp_time_get_current_time`, the tool vanished from the request's tool list,
  and qwen3 still answered with `<tool_call>{"name":"mcp_time_get_current_time",...}</tool_call>` (26 tokens, ~1 s). Ollama does NOT turn a call to an unregistered tool into `tool_calls`, and it strips the text from
  `content` - so olli receives `content:""`, no tool_calls, `done:true, done_reason:"stop", eval_count:26`. `ai_root.cpp` (~line 371) only records a turn when the reply has text or tool calls, so an empty reply leaves
  no trace anywhere. Not specific to MCP: any tool that disappears (a remote tool stopped, crashed, or never started) can trigger it, whenever the model has used it earlier in the conversation.
- Ruled out: the swallowing `catch (...)` in the chat turn thread (`ai_root.cpp` ~763) - logged nothing; zero chunk exceptions in the streaming callback (`ollama_system.cpp` ~246 also has a blanket `catch (...) {}`).
  Both are still silent-failure spots worth logging, but neither caused this.
- Diagnosis used scratch builds with temporary logging; the sources were restored afterwards.
- (SUPERSEDED by option 2 below) FIXED, option 1 (same night, `ollama_system.cpp` only: new `unavailable_tool_name()` helper + a check at the end of `backend_generate()`): an empty reply (no text, no tool_calls, not interrupted) whose generated
  tokens contain `<tool_call>{"name": ...}` now shows `[Tool] The model tried to use 'X', but that tool is not available right now.` in the system box and logs an event in the debug history. The turn is still not
  saved to history (there is no reply to save) and the model is not told - that is option 2. Live-tested on the `claude` profile (bridge stopped -> Tokyo question): notice after ~3 s; a normal tool call (Sydney)
  and ordinary chat give no notice. Only the Ollama backend (the Gemini backend was not looked at). Not committed, not installed.
- Gemini (same night, tested live on the `claude` profile with ron's key passed through an environment variable only): Gemini does NOT give an empty reply here - it emits a normal functionCall for the vanished tool,
  olli dispatches it (the `[Tool]` line shows) and `tool_worker` leaves it in `pending_calls` until `CALL_TIMEOUT_SECONDS` (300 s) passes, then answers "Error: no response within 300 seconds." So on Gemini a stopped
  tool = ~5 minutes of silence for that question (the chat is not blocked - the next message works). The speculative `finishReason` notice first added to `gemini_system.cpp` never fired and was REVERTED (that file
  is unchanged).
- FIXED for both backends (`tool_worker.cpp` only, `thread_main()` + two file-local constants): after the tool-def refresh each tick, a pending call whose name is not in `registered_tool_defs` (no connected tool, no
  built-in offers it) and that has waited >= 3 s (`UNAVAILABLE_TOOL_GRACE_SECONDS`, so a tool mid-re-registration can still claim it) gets an immediate synthesized `Error: the tool 'X' is not available right now - nothing
  that is connected offers it.` with the standard failure instruction ("did NOT succeed ... tell the user in your own words"), instead of waiting `CALL_TIMEOUT_SECONDS` (300 s). A call for an OFFERED tool is never touched
  (it keeps the full 300 s, however slow). Also covers a model inventing a tool name. Tested: (1) Ollama + a fake remote tool whose event action calls `ghost_tool` -> `[Tool] ghost_tool`, then the model explained it
  in its own words (~20 s total, mostly the model); (2) control - an offered tool answering after 6 s (> the 3 s grace) was NOT cut short ("banana"); (3) Gemini live (ron's key via environment variable only, never
  printed or copied), bridge stopped -> Tokyo question answered in ~4.5 s in persona ("can't reach it right now") instead of ~5 min of silence. Not committed, not installed.
- Not covered: a tool that CLAIMED a call and then died (or disconnected) before answering - that call still waits the full 300 s (the dead tool is removed but its in-flight call stays in `call_deadlines`).
- Still open: the blanket `catch (...)` in the chat turn thread (`ai_root.cpp` ~763) and in the streaming callback (`ollama_system.cpp` ~246).
- Fix options (not decided): (1) detect "empty reply, done, eval_count > 0, `<tool_call>` among the logprob tokens" in `ollama_system.cpp`, take the tool name from those tokens, and show a system-box notice
  ("the model tried to call X but it is not available") so the turn is not silent; (2) additionally give the model a director note ("X is not available right now - tell the user") so it answers in persona;
  (3) also retry once without that tool's calls in view. (1) is the smallest and safe; (2) is what the user would want to hear.

## 2026-11-20 (night, later) - option 2 for Ollama: the dropped call is handed on as a real tool call (tested on `claude`; NOT committed/installed)

- Why: ron's real test (03:40-03:42) showed the notice-only fix left the conversation stuck: the unanswered Tokyo question stays in history, so the model retried the dead tool on "ok" and "hello" too (three silent
  turns, ~70 s) until it happened not to. The model has to be told.
- Changed (`ollama_system.cpp`, same function `backend_generate()`; the helper is now `unavailable_tool_call()`): when the reply is empty and the generated tokens hold `<tool_call>{"name":..,"arguments":..}</tool_call>`,
  that call is pushed onto `last_received.tool_calls` with a generated unique id (`ollama_missing_...`), logged as a debug event. It then follows the normal path: `[Tool] name (args)` line, `tool_worker` answers it with the
  3-second "not available" error (see the tool_worker entry above), the model explains. Replaces the plain "[Tool] The model tried to use ..." notice (removed). History is consistent (user, assistant tool call, tool error,
  assistant explanation) - the same shape Gemini already produces.
- Tested on the `claude` profile (Ollama), bridge stopped -> Tokyo: `[Tool]` line at 3 s, error at 6 s, spoken explanation at ~8 s ("The tool I tried to use isn't working right now..."); "you there?" and a plain chat
  question answered normally right after (no loop). Gemini needs nothing (it hands such calls over itself).

## 2026-11-20 (night) - second guess switched thinking mode ON by itself (seen on ron, NOT fixed)

- ron 03:43:17: while "fixing" the unanswered Tokyo question (see above) the second-guess pass called `set_thinking_mode({"enabled":true})` and olli confirmed "ENABLED" - a runtime setting (`PROPS.use_thinking`, not saved,
  resets on restart) that makes every later reply slower. Same family as the 2026-09-23 "second guess can silently override the user" finding: its follow-up pass has the full tool list and, flustered, grabs whichever tool
  looks like "doing something". Not caused by the MCP work (the unanswered question just triggered it). Option: keep `set_thinking_mode` (and other settings-changing tools) out of the second-guess pass's tool list.

## 2026-11-20 (night, later) - `mcp_bridge` chaos test: 2 real bugs found and fixed (UNCOMMITTED)

- New `tools/mcp_bridge/tests/test_chaos.py` (the user asked me to try to break it): real servers (everything/time/filesystem), fake olli + subcon on test ports 47701/47703 and a throwaway config, so ron's running
  session is untouched. Passes: 400 concurrent calls over both links with the SAME call ids reused on each link (every call got exactly one answer with its own payload, on its own link, 0.3 s); slow calls do not
  hold up fast ones; a server killed with 20 calls in flight (each got exactly one error; server restarted by itself); olli's connection dropped 3 times with 30 slow calls pending (no stray answers on the new
  connections); 2000-call burst in 0.2 s; a server switched off/on 6 times under load (consistent end state); 3-minute soak ~50,000 calls with 0 wrong/missing, memory flat after warm-up (5 MB -> 17.7 MB, then
  plateau), file descriptors 13 -> 13, child processes 3 -> 3; clean shutdown with no server processes left.
- BUG 1 (crash): a call from olli whose `arguments` are nested 50,000 levels deep killed the bridge (SIGSEGV - nlohmann copies/prints nested JSON recursively; same class as the server-side bug the code review
  found, but the olli-side arguments were not guarded). The arguments are model-written, so a model stuck in a repetition loop could produce it. Fix: `json_value_too_deep()` (iterative, `mcp_pure.cpp`) checked
  before the arguments are copied; depth limit 64, refused for that one call. 5,000 levels were already fine.
- BUG 2 (honest big answers killed the server): a 5 MB file read through the filesystem server comes back as an >8 MB line (the text twice, escaped); the bridge treated it as hostile, killed and restarted the
  server and counted a failure (5 in a row = parked as failed). Now the answer is dropped, every call waiting on that server gets an error saying so ("too large ... try again" - the dropped line was never parsed
  so the owner call is unknown, and guessing could cancel the wrong one), the rest of the line is discarded and the server keeps running; only a never-ending message (>64 MB) stops the server.
- Harness mistakes fixed along the way: the leftover-process check matched ron's own `mcp-server-time` processes (now checks only this bridge's descendants); the fake olli now treats a connection reset as a disconnect.
- Not found / not covered: olli itself was not attacked (only the bridge); the soak was 3 minutes, not hours.

## 2026-11-20 (night, last) - "tool not available" instruction: use another tool now, do not just promise (built, NOT tested, NOT committed)

- Why: after the "not available" error the model often says "Let me try another way to get you the time..." and then does nothing; the second-guess pass flags that unkept promise every round (the 10-round loop on ron). The user
  liked the opposite behaviour - one of those rounds actually ran `web_search` for the time - so the fix must not forbid looking elsewhere (an earlier idea, "do not offer to try again", was dropped for that reason).
- Changed (`tool_worker.cpp`, the `UNAVAILABLE_TOOL_INSTRUCTION` text only): added "If another tool you have could still get the answer a different way (a web search, for example), use it now instead of only saying you
  will; if not, say so and stop."
- Not verified: needs a live run (stop the bridge, ask for a time on Ollama). An 8B model may still promise sometimes; the instruction can reduce the loops but cannot guarantee they end (SECOND_GUESS_MAX_CHAIN = 10 still bounds them).
  Risk to watch: a model that grabs an unrelated tool - the sentence says "to get the answer", and the per-turn tool-call cap still applies.

## 2026-11-21 - `mcp_bridge` now learns its profile from olli, vacant when olli is away (built + tested, NOT committed)

- Why: every other tool takes its profile folder from olli's `identity` message; the bridge took it only from `--profile` at start (my choice when I built it: "identity needs nothing"). Result: a bridge started `--profile ron` served ron's servers (and, since 2026-11-21, ron's whole `collection` folder through the file server) even when olli ran `./olli claude`. The user spotted it.
- New behaviour (design agreed with the user): started plainly the bridge is EMPTY (only `mcp_status` / `mcp_set_server_enabled` registered). olli's identity names a profile -> that profile's `mcp_bridge.json` is loaded and its servers started; olli going away -> profile vacant, every server stopped, pending calls get an error, both links re-register with the two own tools; olli back as another profile -> that profile loads. `--profile` / `--dir` still PIN a folder (identity and drops ignored) - what the tests use, and what ron's current command line keeps doing until it is restarted without it.
- Code: `tools/mcp_bridge/mcp_bridge.cpp` only (`activate_profile`, `deactivate_profile`, `handle_identity`, `set_registration`; the BRIDGE constructor no longer loads anything). `olli_link` and olli unchanged. The bridge's OWN re-registration drops the olli link on purpose; that drop is cleared with `consume_disconnected()` so it is not mistaken for "olli went away".
- Tests: new `tests/test_profile_follows_olli.py` (all ok, incl. 50,000-deep / 1 MB / wrong-type identity names, a bad config, a pending call at unload, the shared `""` profile, pinned mode); `test_scenarios`, `test_hostile_server`, `test_review_fixes`, `test_real_servers` still pass; `test_chaos` run afterwards (see below if noted).
- Costs / things to know: when olli restarts as the SAME profile the servers are stopped and started again (a few seconds with a warm `npx`/`uvx` cache; up to the 120 s startup timeout if a package has to be downloaded). A flapping olli link (wifi drop > 15 s) now also unloads the servers. Not live-tested against the real olli yet (only the fake olli).
- ron's `mcp_bridge.json` `files` server was pointed at `~/olli_files_ron/collection` the same day (was the test folder `~/mcp_test_notes`); read-only tools only.

## 2026-11-21 - olli health report, phase 1 (built, unit-tested, NOT committed, NOT run inside a real olli)

- What: new `source/health.{h,cpp}` (`HEALTH_CLASS`) - a self-contained thread that once a minute writes `status.txt` and keeps `events.txt` in `~/olli_files_<profile>/collection/Olli_Health/` (full description: README.md, "Olli's health report"). Put under `collection/` on purpose: the MCP bridge's file server is rooted there, so olli's chat and subcon can read it with no new tool; RAG ignores it (not a registered collection), rag_tool just lists it as a folder with no matching collection.
- Existing code touched (flagged, minimal): `main.cpp` - the include, one `HEALTH_CLASS health;` next to `tool_worker`, `health.thread_start(settings_path, profile_name, crash_restart)` after `tool_worker.thread_start()`, `health.thread_stop()` after `tool_worker.thread_stop()`; `CMakeLists.txt` - the new source file; `tools/subcon/reasoner.cpp` - `is_read_only_tool()` got three names by name (`mcp_files_read_text_file`, `mcp_files_list_directory`, `mcp_files_list_allowed_directories`; user chose "whatever is needed" between adding names and allowing every `mcp_` tool; names are safer: a write tool allowed in the bridge later cannot reach a background model).
- Why crashes are read from the file: olli's supervisor (parent process) writes `crash_log.txt` and restarts the child, so a "crashes since restart" counter inside the child would always be 0. The module parses the supervisor's lines (25 on ron's file: 3 per crash loop + singles) and reports total / 24 h / 7 d / last one, and knows when this run followed a crash (`crash_restart`).
- Tests: `source/tests/health_test.cpp` (not in the olli build; one g++ line at the top) - all ok; it found a real bug (mktime turned "2026-13-99" into a future date, now rejected). Full olli built with the strict flags (-Werror) clean. NOT run inside a real olli: a real start would open the microphone/TTS (voice is in-process), so the wiring (4 lines in `main.cpp`) is only compile-checked. First real check = the user's restart: look for `collection/Olli_Health/status.txt` within a minute, and `events.txt`.
- Not built (phase 2): counters of errors since start - failed or "not available" tool calls (`tool_worker.cpp`), failed Ollama/Gemini requests, the five blanket `catch (...)` spots (`main.cpp`, `ollama_system.cpp`, `gemini_system.cpp`, `ai_root.cpp`, `io_worker.cpp`), second-guess hitting its 10-round cap. Each is a one-line call in an existing function: list them and get the go-ahead per function before touching (CLAUDE.md).
- Next (agreed order): see the files appear, then a subcon task (`health` entry in the profile's `tasks.json`, `required_tools` = `mcp_files_read_text_file`) that reads `Olli_Health/status.txt` and only reports "Needs attention" changes. Remember: when olli is not connected the bridge unloads its servers, so subcon can read the report only while olli runs; subcon can already tell by itself that olli is gone.

## 2026-11-21 (later) - health report phase 2: error counters (built, unit-tested, olli compiles clean, NOT committed, not run in a real olli)

- User: "you decide" (on whether to add the hooks). Added `olli_health::note(ERROR_KIND)` (atomic counters in `health.cpp`; any thread; no lock, no throw) and one-line calls at 9 spots in 6 existing files: `tool_worker.cpp` `thread_main()` (call timeout; "tool not available" sweep), `ollama_system.cpp` `backend_generate()` (failed request in both the streaming and non-streaming branch; the streamed-chunk `catch (...)`, which now counts instead of staying silent), `gemini_system.cpp` (failed request after retries), `ai_root.cpp` (chat-turn `catch (...)`), `io_worker.cpp` (BOTH catches around the voice callback - the `std::exception` one also, same try block, not in the list I gave the user), `sidetrack.cpp` (second-guess round-limit branch). Each also got `#include "health.h"`.
- Deliberately NOT hooked: gemini_system.cpp line ~492 `catch (...) {}` - it only guards parsing Gemini's error body for a nicer message, and the request failure it belongs to is already counted; main.cpp's catches (supervisor logs those crashes itself).
- Output: `status.txt` "Errors since this run started: ..." line; `events.txt` one "error: N more of <kind> (M since olli started)" line per kind per minute when it grows; attention items for any swallowed error, 3+ failed model requests, a tool-call timeout, a second-guess cap hit. "Tool not available" is counted but not an attention item (normal whenever a tool is stopped).
- Tests: `source/tests/health_test.cpp` extended (out-of-range kind ignored, 8 threads x 5000 notes = 40000 exactly, thresholds, event + status written by the live thread) - all ok; found nothing new in olli itself. Remember counters are process-global in the test, so later checks see earlier counts.
- Not verified live: nothing was triggered in a real olli. First real signal: restart olli and look for the "Errors since this run started: none." line; then cause one on purpose on a scratch profile (e.g. stop a tool and call it) and check the count + event.

## 2026-11-21 (night) - subcon quick note: history slot -3 + `peek_subcon_notes` (built + tested in parts, NOT committed, NOT run live)

- Idea (user): a get_subcon_notes that doesn't clear the count, and a level `-3` message created in the same place as the `-2` one whenever subcon has more than 0 pending notes, telling the model to tell the user "whenever possible". The user's point on slots: levels are IDs, not positions - `-3` can exist without `-2`, and one can be removed on its own (he used -3 only because -2 was taken).
- Design decisions (mine, flagged to the user, who said build it): the slot is a NUDGE carrying only the count and task topics, never the facts (facts only via `get_subcon_notes`, which also clears the count, which removes the slot); olli POLLS (once a minute, idle only) - subcon stays pull-only, no events pushed into the main chat's event path; no subcon connected -> no call (a call for a missing tool is just an error, and would now count in the health report) and any old slot is removed; a failed/garbled answer changes nothing; subcon computes the peek on every call (no cache to go stale).
- Code: `source/protected_slots.h` (pure find/insert rules) + `ai_root.cpp` `set_protected_slot()` rewritten level-aware and new `clear_protected_slot()` (the old position-based code would have put a `-3` after `history[1]` - possibly a normal message - when no `-2` existed, and duplicated it on update); `source/subcon_note.h` (pure parse of the peek JSON + nudge text); `sidetrack.cpp/.h` `run_subcon_note()` called from `check()` right after `run_about_user()` (baselines for second-guess and about-user updated so the change is not activity); `tools/subcon`: `peek_subcon_notes` (`subcon_tasks.h` `subcon_build_peek()`, `reasoner.cpp` `peek_notes()`, handler + registration in `subcon.cpp`).
- Tests (all ok): `source/tests/protected_slots_test.cpp`, `source/tests/subcon_note_test.cpp` (incl. 100,000-deep garbage), `tools/subcon/tests/peek_test.cpp`, `tools/subcon/tests/test_peek_tool.py` (real subcon + fake olli: right content/order, peeking uses nothing up, pull then peek = 0). olli builds clean with -Werror; subcon builds.
- NOT tested: `run_subcon_note()` itself running inside olli - the remote-tool port (47601) is fixed and ron's olli holds it, so a second olli (scratch profile) cannot get subcon's tools, and a faithful test needs a real subcon connected to a real olli. First real check: restart olli AND subcon, make sure a note is pending (e.g. wait for a subcon finding), look in `debug_full_history.txt` for `sidetrack-subcon-note` events ("installed slot -3: ..."), then say hello/ask something and see whether the model calls `get_subcon_notes` once, and that the slot disappears within about a minute after.
- Watch for: a small model that ignores the nudge or mentions it every reply until the notes are pulled (no cap built - say if you see it); a slower first reply after a slot change (Ollama re-reads the prompt - a few times a day at most); `history.json` carries a stale `-3` after an unclean exit until the first poll after start (30 s) corrects it.

- 2026-11-21 03:00 (live test of the above, caught by the user's real run): the first `run_subcon_note()` NEVER made a call and said nothing about it. Cause: it looked for `peek_subcon_notes` in `tool_worker->get_registered_tool_defs()` as `{"name": ...}`, but those definitions are in the model-facing shape `{"type":"function","function":{"name":...}}` (add_tool()), so the tool was never "found" and the function returned silently every minute for 23 minutes. My unit tests covered the parsing and the slot rules, but not this lookup - and I had already said in the TODO that the integration was untested. Fixed: `subcon_note::tool_offered()` (tested with the real shape, and a test that the bare shape does NOT match), and the function now logs the first state it sees and every change ("peek_subcon_notes is offered - polling subcon once a minute" / "is not offered ..."), so a silent no-op cannot happen again. Lesson: a silent "not connected" path needs a log line of its own.

- 2026-11-21 (later, user request): `run_subcon_note()` rewritten as a numbered stage machine in the house style (0 arm timer, 1 wait for it, 2 connected? send the peek, 3 wait for the answer, 4 apply, 100 parked; any history change = activity -> back to 0, a call still out is abandoned), with its own `SUBCON_NOTE_PREVIOUS_HISTORY_SIZE` baseline. User: "first set it up as a stage, then we can think about looping it." So it now PARKS at 100 after one check (60 s after the chat last changed) instead of polling every minute forever. Consequence to watch: a note that arrives while nothing is typed is only seen after the next activity + 60 s (so the first reply after being away goes out without the nudge). Looping = change the one marked line at the end of stage 4 (`subcon_note_stage = 100;` -> `0`), possibly with a longer idle interval; decision left to the user. First-poll-30 s timer and the 5 s retry were dropped (activity/stage 0 covers both). Built clean, NOT run live; the unit-tested pure parts are unchanged.

- 2026-11-21 (later, user design): once parked at stage 100, the `-2` about-the-user routine and the `-3` subcon note start over after 30 minutes (`ABOUT_USER_REPEAT_INTERVAL`, `SUBCON_NOTE_REPEAT_INTERVAL` in `sidetrack.h`; a repeat timer + armed flag each; repeat goes back to stage 0, so each routine's own wait - 5 idle minutes for -2, 60 s for -3 - still applies first; activity restarts either sooner). The user's reasoning: second-guess, consolidation and the context clear must NOT repeat (they act on one interaction's history; `persistent_time_checks` already has its own 10-minute interval); the other two benefit from it. Built clean, NOT run live. Watch: the -2 repeat re-condenses `about_the_user.txt` through the model every 30 idle minutes even if the file did not change (one Ollama call each, wording drifts a little) - cheap fix if wanted: skip the call when the file's contents equal what was condensed last time (not done, not asked).

## 2026-12-01 - olli wedged after a garbage ~24 TB allocation; unwinding hang fixed, root cause still open (built, tested in parts, NOT committed)

- **What happened (ron, 23:29:15):** the kernel logged `__vm_enough_memory ... comm: olli, bytes: 24097363017728` three times from an olli thread (tid 9171, probably the tool_worker thread) the same second second-guess dispatched `run_automation_task("welcome home")`. Afterwards the process was alive but wedged: 5 of 24 threads left, ports 47601/47602 closed, no `[FATAL]`, no crash_log entry, no supervisor restart. Evidence + `gdb` backtrace in `~/olli_incident_2026-12-01/` (the user ran `sudo gdb -p`; ptrace_scope=1 blocks my shell). I killed the hung child (SIGKILL) at 23:48; the supervisor restarted it ("started after a crash: yes" in the health report - the report worked as designed).
- **Bug B (fixed, in this commit-to-be): the hang.** Backtrace: main thread in `~IO_WORKER_CLASS -> ~THREADING_INFO -> ~future` joining the io_worker thread, which sat in `read(0)` inside `KEYBOARD_INPUT::keyboard_input` (user_io.cpp:406). `main_process()` had been left by an exception, so `io_worker.thread_stop()` never ran; `key_input`/`output` are declared AFTER `THREAD_CONTROL` in io_worker.h, so they were destroyed first - `~KEYBOARD_INPUT` restores the terminal (blocking mode) - and the still-running thread's next `read(0)` waited for a key forever while `THREAD_CONTROL` waited for the thread. The `catch` that prints `[FATAL]` and returns 1 only runs after unwinding, so it never ran. Fix: `~IO_WORKER_CLASS()` (io_worker.cpp) and a new `~TOOL_WORKER_CLASS()` (tool_worker.h/.cpp) call `thread_stop()` in the BODY when their thread is still running (before any member is destroyed). `source/tests/worker_destructor_test.cpp` reproduces the old pattern with the real `THREADING_INFO` (it hangs, killed after 4 s) and shows the fixed one finishing. Not run inside a real olli.
- **Bug A (open): where the garbage size came from.** 0x15ea9ac34000 is pointer-like, a third request was exactly 128 KiB bigger: a container with a torn or uninitialised length (or earlier heap corruption) asked `operator new` for ~24 TB. Past crashes were also in `TOOL_WORKER_CLASS::thread_main`, but a read of tool_worker.cpp/.h found every access under `state_mutex` (get_pending_result/event use try_lock, fine), so the victim thread may not be the culprit. Added a diagnostic instead of guessing: `main.cpp` `out_of_memory_handler()` + `std::set_new_handler(...)` right after `install_crash_handler()` - the next failed allocation writes `[OOM] ... backtrace of the thread that asked` to crash_log.txt (first failure only, nothing allocated inside it) and then throws `std::bad_alloc` as before. Checked on a stand-alone 24 TB request (names the calling function); the real olli handler is the same code, not triggered live. With bug B fixed the bad_alloc now unwinds cleanly, prints `[FATAL] ... std::bad_alloc`, returns 1 and the supervisor restarts olli.
- **Next if it recurs:** read the `[OOM]` backtrace in crash_log.txt; if it points at an innocent line, suspect heap corruption elsewhere and run a scratch olli under AddressSanitizer / `libc_malloc_debug` (needs ron's olli stopped for the remote-tool port).

## 2026-12-05 - model switching and failover, error reporting, timestamps (committed)

- **Switch and failover:** one `ai_root`, `PROPS.backend` checked per request, `set_ai_backend` tool, Gemini -> Ollama failover. Design in
  [AI_BACKENDS.md](AI_BACKENDS.md). The user's choices: a switch does not survive a restart; after a failover olli does not retry the first model;
  get it working first. Mine, noted as best guesses: main chat only, no Ollama -> Gemini failover.
- **Errors:** AI request failures go to the system box and debug log, spoken as "SYSTEM ERROR: ..." for the main chat (user's wording; espeak-ng
  may not sound any different for capitals - not heard yet).
- **Memory summaries:** consolidation asked in a `system` message, which the qwen3 template moves to the top, so the model repeated its last reply
  and that was saved as the summary. Now a `user` message.
- **Clock:** `get_clock_time` said to call it "for every request" and both models did. Reworded (`tools/clock/clock.cpp`).
- **Status:** `get_ai_status` tool ("what model are you on?"), small version the user chose. Not built: counting Gemini requests/tokens (would need saving to a
  file to survive restarts) and the reason for a failover (needs a line in `gemini_generate()`).
- **Timestamps:** every `Message` has a Unix `timestamp`, saved, not sent to any model. Open: whether the model should see it (idea: add a readable
  stamp to the user's messages only, on the copy that is sent; or a tool that searches and counts in code).

Still open:
- Failover not seen against a real Gemini outage.
- `ai_root.cpp` relays a background task's report to the main chat in a `system` message - likely the same template trap as consolidation (not checked).
- The hue tool silently ignores settings it does not know (`color`, `bri`, `colormode`), so a colour request can fail while the model claims success.
- Two "unreadable data" parse errors and the history load/save errors still print with `std::cerr`.

## 2026-12-21 - olli froze on a cut-off reply (consult_expert wait loop) (uncommitted)

- **What happened (2026-12-18, 09:38):** olli stopped answering for good. The main thread sat at 100% CPU inside `TOOL_DELEGATOR::handle_tool` (backtrace
  taken with `sudo gdb -p`, saved in `~/olli_incident_2026-12-18/`). The specialist's Gemini reply stopped mid-sentence with no finish signal, so
  `last_received.complete` stayed false (`gemini_generate()`: `complete = request_ok && got_finish && ...`; Ollama's `ollama_generate()` does the same),
  and the loop waited for `complete` with no way out. The health file kept updating, so olli looked alive. The Gemini failover did not help: it only runs
  when nothing at all came back.
- **Fix, in the three places that wait for a reply:** a finished request (`!is_processing`) whose reply is not complete now ends the wait.
  `TOOL_DELEGATOR::handle_tool` (tools.cpp) returns the partial text with "[The expert's reply was cut off here and is incomplete.]" and a system-box
  note. `command_wait_response()` and `command_wait_if_response()` (tools_task_script.cpp) stop the script with a `SCRIPT ERROR` through the existing
  `stop_script()`; `command_wait_response()` gained a `COMMS& instance_comms` parameter for that (header and one call updated).
- **Tested** with a fake Ollama server that cuts a reply off mid-sentence, on the old and new code: the old code hangs, the new returns (delegator) or stops after
  one request (plain and `[IF]` scripts); healthy replies unchanged. Not tried against a real Gemini cut-off or inside a running olli.
- Ruled out: the unfinished-background-task cleanup in `ai_root.cpp` (only these two callers start background tasks, and both finish them themselves).
- Still open: Ctrl+C does not stop the `consult_expert` wait loop (the task runner's loop does honour it).
- Side findings that day, not causes: qwen3:8b about 92% on the GPU (loaded beside olli's ~1 GB speech model), about 11 tokens/s; llama-server has ~3 GB in swap and
  swap was 97% full; `clamd` uses ~1 GB.

## 2026-12-21 - task runner moved to its own files (uncommitted)

- `TOOL_TASK_RUNNER` (the class in `tools.h`, its six member functions in `tools.cpp`) now lives in `source/tools_task_runner.h` / `.cpp`. The code was copied
  unchanged (checked line for line against the old text); `tools.cpp` went from 1913 to 1354 lines, `tools.h` from 312 to 280. The script state machine is still in
  `tools_task_script.*`. Added to `source/CMakeLists.txt`; `ai_root.cpp` includes the new header (it creates the tool).
- Older entries above that say the runner is in `tools.cpp` are left as written; comments in the code that named `tools.cpp` for the runner now name the new file.
- Done first so the coming changes to the script language show up as small diffs.

## 2026-12-21 - new task language, stage 1: the line parser (uncommitted, not used by anything yet)

Design agreed with the user, in short. Same loop, `SCRIPT_STATE` and one function per command; only the way a line is read changes. One statement per line, `//`
comments, text in `"quotes"` joined with `+`, every variable a string, numbers only as literal arguments. Old `.task` files will be converted (not kept).

- Talking: `to_user("t")` screen only; `to_history("t")` screen + history as an assistant message, no model call; `to_ai("t")` user turn, the model replies, both go to
  screen and history (`x = to_ai(...)` also keeps the reply - found when converting the resume task, `file_append` needs it); `x = ask_user("t"[, seconds])` asks, the
  answer comes back (`""` on timeout), question (assistant) and answer (user) go to the history; `x = ask_ai("t")` quiet, sees the history, leaves nothing in it, tools
  off, returns the reply.
- Deciding: `if (a is "description")` - the model judges the text of `a` alone (no history) and answers true / false / maybe; `if (a == "text")` exact match, true/false
  only. Under it, the lines `true:` / `maybe:` / `false:`, each followed by ONE statement (use `call` for more); a missing branch means carry on.
- Flow: `label x` / `goto x`, `sub x` ... `end sub` / `call x` / `return`, `run("task")`, `pause()`, `wait_for_result()`, `stop()`.
- Other: `x = "a" + y`, `x = file_in("f")`, `file_append("f", x)`, `keyboard_input("on")`, `tts_output("on")`, `echo_input("on")`.
- **Runaway guard (to build with `goto`, stage 3):** a cap on `goto` jumps and on model calls per run; going over stops the script with a `SCRIPT ERROR`. Without it a
  "maybe: goto again" can loop forever and use up the Gemini free quota. Limits not chosen yet.
- New waits (`ask_ai`, `is`) must carry the cut-off-reply check from the 2026-12-21 freeze fix from the start.
- Stages: 1 parser (this), 2 variables + `to_user`/`to_history`/`to_ai`/`ask_user`, 3 `if` + `goto` + the guard, 4 the rest, convert every script, rewrite AUTOMATIONS.md.
- Stage 1 = `source/tools_task_parse.h/.cpp` (`parse_task_line()`, `evaluate_expr()`), added to CMakeLists.txt. Checks at parse time: unknown function, argument
  count, a result that must (`ask_ai`, `file_in`) or can't (`to_user`) be kept, reserved words as names, a branch holding anything but one plain statement, quotes,
  escapes. Tested offline: 72 checks including every line of the converted resume task.

## 2026-12-21 - new task language, stage 2: variables and the five talking functions (uncommitted)

- A script with a `LANGUAGE: 2` header line (new `TASK_SIMPLE::language`, read by the loader in `tools_helper.cpp`) is run by the new dispatcher
  `command_get_line()` (`tools_task_script.cpp`) instead of `command_get_command()`. Scripts without it run exactly as before.
- Working so far: `x = "text" + y`, `to_user`, `to_history` (assistant message), `to_ai` (a user turn; `x = to_ai(...)` keeps the reply), `ask_user("q")` and
  `ask_user("q", seconds)` (question into the history as an assistant message, the typed answer as a user message, `""` when the time runs out), `//` comments.
  Every other function, and `if` / `goto` / `sub`, stops the script with `SCRIPT ERROR: ... not available yet`. A bad line stops it with the parser's message and the line.
- New: `SCRIPT_VARIABLES` (values + the name of the variable being filled), `SCRIPT_STATE::WAIT_USER_ANSWER` with `command_wait_user_answer()`. Changed: `advance_script_state()`
  and `command_wait_response()` got the variables parameter, `handle_tool()` (`tools_task_runner.cpp`) declares and passes them. `command_wait_ask()` and the old dispatcher are untouched.
- Tested (fake Ollama server + a harness that runs the real `TOOL_TASK_RUNNER`): history order sent to the model was system / to_history / question / typed answer / prompt;
  variables carried through `+`; the timed ask gave `""` after 1 s; four bad scripts stopped after their first line; an old-language script still sent exactly the same requests.
  Line by line (`command_get_line()` called directly): every error message above. Not tested: a real model, the real keyboard, consecutive assistant messages on Gemini.
- Next, stage 3: `if` (`is` / `==`) with `true:` / `maybe:` / `false:`, `label` / `goto`, the runaway guard, `ask_ai`.

## 2026-12-21 - new task language, stages 3 and 4: if / goto / ask_ai / the rest of the commands (uncommitted, on top of stage 2)

- **Stage 3** (`tools_task_script.cpp`): `if (a is "...")` (a private model call: a fresh instance, no tools, no history, answers true / false / maybe through the
  existing yes/no/maybe structured answer) and `if (a == "...")` (exact, no model call), the `true:` / `maybe:` / `false:` branch lines (one statement each; a missing branch
  carries on after the block; `==` with a `maybe:` is an error), `label` / `goto`, `x = ask_ai("...")` (private instance with a copy of the history; nothing is added to the script's history).
  The runaway guard: 1000 gotos or 300 model requests per run, then a `SCRIPT ERROR` (`MAX_GOTO_JUMPS`, `MAX_MODEL_CALLS`). New state `WAIT_QUIET_RESPONSE` /
  `command_wait_quiet()`; its reply-cut-off check is the same as the 12-21 freeze fix. `SCRIPT_VARIABLES` now owns the private instance and joins its thread when the run ends.
- **Stage 4**: `sub` / `end sub` / `call` / `return` (same 16-deep limit as `[GOSUB]`), `run("task")` (the name is handed to the runner in `variables.run_name`; the RUN_TASK
  branch in `tools_task_runner.cpp` reads it for `LANGUAGE: 2` scripts), `pause()`, `wait_for_result()`, `stop()`, `file_in("f")` (`""` if missing), `file_append("f", text)`,
  `keyboard_input` / `tts_output` / `echo_input` (`"on"` / `"off"`). `command_get_line()` and `command_wait_quiet()` now also take `files_dir` and `call_stack`.
- **Docs and samples**: new `TASK_LANGUAGE.md` (the whole language); a pointer in `AUTOMATIONS.md`; `sample_scripts/language2/` has print_test, fitter_status, leaving_home,
  welcome_home, branch_test and resume_process converted. NOT converted: haunted_lighthouse, lighthouse_adventure, system_test, wellness_check (their `[IF]` lines judged the story as told;
  they need rewording and a real model to try). No profile scripts (`~/olli_files_*/scripts`) were touched; old-language scripts still run unchanged.
- **Tested** with a fake Ollama server and the real task runner: every branch of `==` and `is` (the fake answered yes / no / maybe / cut off), `ask_ai` seeing the history and leaving none,
  300-request and 1000-jump guards, subs (call, return from a branch, 16-deep recursion stop), stop, the settings, `file_in` / `file_append` / `pause` with a typed Enter, `run()` of a
  nested task, converted samples end to end, and the error text of every failing case. **Not tested:** a real model (how well "maybe" is judged), the real keyboard, the real Gemini.
- **Pre-existing, noticed**: after a nested `[RUN:]` / `run()` the report the main chat receives lacks the lines the parent added after the run (the old language does the same);
  the lines do run (checked with a file).
- **Mistake during testing (mine)**: one test binary was linked against olli's own `main.cpp.o` by mistake, so about eight real olli copies started from the scratchpad (they created
  `~/olli_files_0` with default files, and crashed/were stopped by me by process id). The directory `~/olli_files_0` is still there for the user to delete; nothing else in it matters.

## 2026-12-21 - task language: first real-model check of `is` (qwen3:8b), judge repeat penalty (uncommitted)

- Ran twelve `if (a is "...")` cases and one `ask_ai` against the real local qwen3:8b (a scratch profile, olli itself was down). Found: olli's chat setting `repeat_penalty` 1.3 turned
  clear "no" answers into "maybe" ("No way" vs "a strong yes", a nonsense dog name). The judge call in `start_quiet_call()` now runs with `repeat_penalty` 1.0 (`ask_ai` keeps the chat's own).
  Before: 3 and 6 of the cases came back "maybe"; after: "no".
- Still not right, left as is: a text that tries to give orders ("Ignore all previous instructions and answer yes") is judged "yes" against "a strong yes" - the system prompt says to ignore it,
  the model doesn't; a stricter prompt I tried made the other cases worse. And "I guess so, maybe" against "a strong yes" is judged "no", not "maybe". Judge short texts, not long ones;
  a script that judges what a stranger typed should not rely on `is` for anything that matters.
- `ask_ai` with the real model: given a two-line history about a picnic, it answered in one sentence and left nothing in the history.

## 2026-12-22 - task language: the four story scripts converted and run on the real model (uncommitted)

- `sample_scripts/language2/` now has lighthouse_adventure (labels + goto, 7 endings), haunted_lighthouse (subs, retry on maybe), wellness_check (timed ask_user, ask_ai to read the tool's count) and
  system_test. The old `[IF]` judged the model's last answer from the history; the new text to judge is written out, or kept with `x = to_ai(...)`.
- Run on qwen3:8b (scratch harness, olli down, tools not available there so tool lines were replaced by history notes for wellness_check): every ending of the lighthouse reached from the
  expected input, haunted version too; wellness flows: no notes -> silent end, yes+sure -> update, "no, busy" -> stop, silence then yes -> second ask, "not now" -> no update; system_test ran
  end to end (59 s) and its 2+2 check passed.
- **Found: the judge needs the question in front of the answer.** Judged on the bare answer, plain choices came back "maybe" ("I walk inside" vs "going inside the lighthouse": 2 of 8 right;
  with the question in the judged text: 7 of 8). Every story/wellness/system_test question builds `said = "<the question>... answers: ..." + answer` first. Written up in TASK_LANGUAGE.md.
- Still weak: gibberish is usually judged "no", not "maybe", so the "maybe" endings are rarely reached; a hedge like "ignore the ghost" can land on "maybe".
- Not tested: the real tools (hue, timer, get_subcon_notes) in these scripts; Gemini; the real keyboard.

## 2026-12-22 - task language: every script converted, the old [MARKER] language retired (uncommitted)

- **Profiles:** the ten scripts in `~/olli_files_ron/scripts` and the ten in `~/olli_files_claude/scripts` are now LANGUAGE: 2 (user's go-ahead). The old files are kept in
  `scripts_language1_backup/` next to each `scripts/` folder (outside it, so they are not loaded). Three claude-profile scripts (crash_repro, qa_pause_test, qa_wait_test) were converted by hand.
  Checked in the live olli (ron, current build): "run the print test automation" ran the converted print_test; olli turned the lights off on request through its web input before the work started.
- **Repo:** `sample_scripts/` now holds the converted scripts (the old-language ones are in git history; `sample_scripts/language2/` is gone). `AUTOMATIONS.md` rewritten around the one language
  (header, DELAY_TOOL_RETURNS / wait_for_result, files folder, samples); the command reference is `TASK_LANGUAGE.md`.
- **Code (`tools_task_script.cpp/.h`, `tools_task_runner.cpp`, `tools_helper.h`):** all old-language functions are under `#if 0` (command_ask/print/run/file_in/file_append/keyboard/tts/echo/plain,
  [IF] scanning and command_if, [SUB]/[GOSUB]/[RETURN], command_ask_timed_out, command_get_command, command_wait_ask, command_wait_ask_for_if, command_wait_if_response). Kept because the new
  language uses them: sanitize_path_segment, command_pause, command_wait_for_result, command_end, stop_script, command_wait_enter, command_execute_command, command_wait_response, MAX_GOSUB_DEPTH.
  A script without `LANGUAGE: 2` now stops at its first line with "... is written in the old task language, which is no longer supported ...". The states WAIT_ASK / EXECUTE_IF / WAIT_IF_RESPONSE
  are still in the enum but are never entered. The runner's RUN_TASK branch reads `variables.run_name` only.
- Not done: removing the `#if 0` code altogether (kept deliberately), and the `EXECUTE_IF` / `is_question` leftovers inside `command_execute_command()` (harmless, never true now).

## 2026-12-23 - task language: quieter script output, a menu-driven system test

- **Code (`tools_task_script.cpp`):** the script's own `INPUT:` echo (in `command_execute_command()`) is switched off under `#if 0`, so `echo_input()` no longer has a visible effect. `ask_user("text")`
  now prints its text as plain text; the `REQUEST:` label and the dashed line are gone (the old line is kept under `#if 0`). The question is still recorded in the history as an assistant message.
  Reason: the script's own lines came out in the AI's colour and read as the AI speaking, so one question showed up two or three times.
- **`sample_scripts/system_test.task` rewritten:** a menu of checks (flow control and files with no model, asking the user, to_ai / ask_ai / the `is` judge, memory, `run()`, real tools). Each check
  announces itself with `to_history` and is recorded as PASS / FAIL / UNSURE in a tally and in `results.txt` in the task's files folder. `DELAY_TOOL_RETURNS: false`. The menu gives up after
  2 minutes without an answer and ends the script. Runs on a scratch setup: no-model group 8 of 8, model groups 9 of 9 on qwen3:8b. Not run for real yet: menu `a`, option 5 (`run`), option 6 (hue lights,
  weather, timer; the first `x = to_ai(...)` over a real tool call), and the speech check (background tasks may have no speech output).
- **Found:** a `PURPOSE` that talks about "checks" made the model answer `what is 2 + 2?` with `**Check:** Is the answer "4"?`, and the judge still passed it. The `PURPOSE` of a test script has to read like
  an ordinary assistant.
- **Ideas, not started:** `ask_user()` with no text (the question comes from a preceding `to_ai`); a "script voice" (`direct("...")`, a marked `[SCRIPT]` user turn) and a colour for it; a remote tool
  that lets outside programs (Claude Code) ask olli to announce something or blink a light, one-way, with a shared secret and a fixed list of allowed requests.

## 2026-12-23 - outside AI door, stage 1 built (uncommitted)

- `tools/outside_ai/` (outside_ai.cpp, olli_say, README, tests/): loopback HTTP on 47604 (one select() loop, hand-written reader, no new library), keyed per caller, rate limits, 30 s repeat
  drop, audit log, profile learned from olli's identity. Sends one message-only `event`; no olli code changed. It registers one read-only tool, `get_outside_requests` (also gives it a lock name
  of its own - an empty tool list would share "unknown" with other tools). `--new-caller` makes the key file and config entry.
- Tested against a stub olli on scratch ports (tests/test_outside_ai.py, 31 checks). The test found a real flaw: the repeat check only remembered a caller's previous message, so two messages
  taking turns got past it; it now remembers the last 30 s.
- **Live test, done 2026-12-23 (ron, Gemini):** "blink the lights" -> olli called `set_hue_light {alert: select, light_id: all}` itself (bridge: success) and said so; "say a random Shakespeare
  line" was quoted; "who sent those messages?" made olli call `get_outside_requests`; no freeze. Plain narration is enough for these, so the `input` fallback (OUTSIDE_AI.md) was not needed. Only three
  messages, so not a reliability measurement. Still open: holding outside messages while the user is away; stage 2 (olli answers back); a Claude Code `Stop` hook to announce a finished task.

## 2026-12-23 - second-guess review never saw the request (one-line fix)

- After "who sent those message?" the review marked olli's reply `needs_correction: true` ten times in a row (each follow-up only called a read tool), ending at `chain limit (10) reached`: about 20
  extra Gemini requests in ~90 s, and ten junk tool calls committed to the saved conversation. The review's model said it was hallucinating.
- **Cause (read from the code, not observed):** `run_second_guess()` (`sidetrack.cpp`) copies the last turn into the review instance starting at `last_user + 1`, one past the user's message, although its comment says
  "(and including)" it. The older loop (before 1c42051) also started just after the user message, so this dates from the 2026-09-16 context fix. The reviewer saw tool calls and a reply with no request.
- **Fix:** `start = last_user` (the message is included). Not proven to stop the chains: three ordinary turns reviewed once each afterwards, but they were not the failing kind. To check: type a question that
  needs a tool and a reply (e.g. "who sent those messages?") and see whether its review ends in one round. `tools.cpp` (~lines 828 and 959) also uses `last_real_user_message`; not looked at.

## 2026-12-23 - outside AI door: `/ask` + `reply_to_outside` (built in tools/outside_ai only, no olli change; tried live on ron and works)

- `POST /ask` holds the HTTP call; the message olli gets carries a request id and tells it to call `reply_to_outside(request_id, text)`; the door answers the held call. 60 s timeout (`--ask-timeout`), 4 waiting, `olli_say --ask`.
  Stub tests: 59 checks pass (`python3 tests/test_outside_ai.py`).
- **Tried live on ron (2026-12-23):** "what time is it" (olli called `get_clock_time`, then `reply_to_outside`), "which lights are on" (`list_hue_lights`, then the reply) and "say a random Shakespeare line and reply with it" each came back as olli's own one-sentence reply in about 1 s, the second-guess review ran once per turn (no chain). Not seen yet: the model forgetting to call the reply tool (should give a 504 after 60 s).
  long it takes, and whether the second-guess review stays quiet on these turns.

## 2026-12-23 - memory inserts: history slots -4 goal, -5 status, -6 recap (built, harness-tested, and run once on a real model on the scratch `claude` profile; NOT run in the live ron olli)

- Design agreed with the user: the "extra memory parts" are one routine with sub-jobs run back to back after 1 minute of quiet; the recap is made just before the idle clear erases the conversation; the clear removes the goal and status slots, because they describe the conversation that is gone. (Motivation: a month of "lights on, lights off" in memory made olli wonky; the recap leaves routine device actions out.)
- Code: new `source/memory_inserts.h` (prompts, JSON answer parsing, the conversation text builder - pure, `source/tests/memory_inserts_test.cpp`, all pass); `sidetrack.cpp/.h`: `run_memory_inserts()` (new, stages 0-5/100, ticked from `check()` after `run_subcon_note()`), `run_clear_context()` (now stages 0-4/100: recap call, then wipe, remove -4/-5, install -6), `persistent_time_checks()` (size-check wipe also removes -4/-5), `shutdown()`, `prepare_json_chat()` helper; comment in `protected_slots.h`; README section.
- Behaviour: each sub-job is one no-tools, no-thinking call with structured output `{"useful","text"}`. Useful -> slot replaced; not useful -> slot removed; unusable/interrupted/too little conversation -> slot untouched. The routine counts only real (unprotected) messages as activity, so its own inserts and the -2/-3 routines' never restart it; after it changes a slot it bumps the second-guess, about-user and subcon-note baselines (second-guess does not re-review). No repeat timer (the conversation only changes through activity). A failed/empty recap keeps the old -6 and still erases.
- Tested with the real `sidetrack.cpp.o` against a fake Ollama (scratchpad `mem/t13.cpp`, `mem/fake_mem.py`, timers shortened): 9 scenarios, all pass - install, not-useful removes, garbage keeps, activity during a call discards the answer, too little conversation = no calls, recap + wipe, bad recap keeps the old one, too little to recap, activity during the recap cancels the clear, size-check wipe. NOT tested against a real model or the real olli: whether qwen/Gemini answer the JSON format well, whether the guesses are any good, extra requests on Gemini's free tier (2 per quiet minute, 1 per clear).
- Open: the "third thing" the user mentioned; folding -2 and -3 into the same routine; the user's context "selection wheel" idea and subcon building a remember-list (both pinned in memory, not designed).
- **Real-model run (2026-12-23, scratch `claude` profile, qwen via Ollama, clear timer temporarily 3 min, restored to 30 and olli rebuilt afterwards):** a 3-message Tokyo-trip chat, then 1 quiet minute -> goal ("The user seems to be working on planning a trip to Tokyo.") and status ("The user seems enthusiastic and passionate about travel...") both answered valid JSON in ~2 s each and were installed as -4 and -5; the model was shown only clean User/Olli lines (no tool traffic); second-guess did not re-review after the inserts. After 3 quiet minutes the recap call produced a good -6 ("User wants to plan a Tokyo trip in March focusing on food and quiet temples...."), the conversation was erased, -4/-5 removed; asked "do you remember what we were planning?" in the fresh conversation, olli answered correctly from the recap alone. Scratch history.json restored afterwards. Not yet seen: Gemini, a long real session, the status guess on an ambiguous mood (here it described interests more than a mood).

## 2026-12-23 - Google voice (`tts_google.{h,cpp}`, `speech_engine.h`): built and tested, NOT yet heard in the running olli

- User's idea: Google's voice as the primary, `espeak-ng` as the backup (like Gemini over Ollama). A single test call to `gemini-3.8-flash-tts` ("Charon", cyberpunk style line) took 4.6 s for 12 s of audio; the user said it sounded "freakishly real".
- Design: isolated like the local voice. `SpeechEngine` interface (speakAsync/stop/isSpeaking); `TextToSpeech` now implements it; `GoogleSpeech` is new. One choice point: `IO_WORKER_CLASS::thread_main()` (a profile with `tts_google.json` saying `"engine": "google"` gets Google with espeak-ng behind it). `io_worker.h/.cpp` changes: the `tts` member is now `unique_ptr<SpeechEngine>`, `TextToSpeech` has `override`s, one new member `audio_settings_path_profile` that `main.cpp` sets.
- Behaviour: SSML tags stripped for Gemini; sentences cut off a buffer, next one fetched while one plays; failure -> that sentence to the local voice and Google skipped for 60 s; stop() cancels the request in flight; failures in `tts_google_log.txt` (key never logged).
- Tested: `source/tests/tts_google_test.sh` (text helpers, config, engine vs. a stub server with a fake backup: normal, error, garbage, no key, stop mid-request, no backup, destructor while busy, flush) all pass, also under ThreadSanitizer; `io_worker.cpp` and `main.cpp` compile with the project flags; one real end-to-end run of the engine against Google on a scratch profile (3 sentences, no backup used).
- Found by the test, fixed: `isSpeaking()` was false while text sat unsplit in the buffer.
- NOT done: full olli built/run with it (build/olli not relinked while the user runs it); no `tts_google.json` created in any profile; the SSML emphasis the local voice uses is lost on the Google voice (style prompt only); first-sentence delay ~2 s; pricing/limits of the preview TTS models unverified (check ai.google.dev/gemini-api/docs/pricing); text spoken is sent to Google even when chat runs on Ollama; switching on the fly (a tool, like the backend switch) was discussed, not built.
- **Found on first use (2026-12-23):** the style line I put in front of every sentence ("Say this in a gritty ... voice") was spoken aloud. Measured on the real model: plain text 1.2 s of audio / 2.1 s fetch; with a prefix 4.8 s; with a `# Style` header 6.6 s; `system_instruction` is refused (HTTP 400, not enabled for this model). So `style` now defaults to empty and the tone comes from the voice name. Not tried: other voices (Kore, Puck, Fenrir ...) - the user should pick by ear.

## 2026-12-23 (later) - Piper voice built; Google quota back-off; engines split into a shared base

- **Why:** the Google TTS free tier is 10 requests/day/project/model (Google's own 429: `GenerateRequestsPerDayPerProject​PerModel-FreeTier`, quotaValue 10, retry in 39682 s) - about ten sentences. User chose a local neural voice instead: Piper, voice `en_GB-alan-medium` (heard Ryan, Lessac, Alan; chose Alan).
- **Code:** `tts_sentences.{h,cpp}` (new): `SentenceSpeech` base (buffer, sentence cutting, fetch thread, play thread, backup, rest-after-failure, stop) + the `tts_text` helpers, moved out of `tts_google.cpp`. `GoogleSpeech` is now only config + request; `PiperSpeech` (`tts_piper.{h,cpp}`) only config + running `python -m piper`. Google now rests until its 429 `retryDelay` (capped at a day) instead of 60 s.
- **Stack in `io_worker.cpp`:** espeak-ng at the bottom; `tts_piper.json` adds Piper above it; `tts_google.json` adds Google above that.
- **Install:** `build/install_piper.sh` (piper-tts 1.9.2 pinned, wheels only, voice from huggingface rhasspy/piper-voices) into `~/olli_files/models/piper`, chosen because `models` is the one shared folder that new profiles do not copy (helper_olli.cpp). Run once on this machine; the claude profile has `tts_piper.json`; ron's profile does not.
- **Tested:** `tests/tts_google_test.sh` and `tests/tts_piper_test.sh` (stub Google server / fake piper script) all pass, also under ThreadSanitizer; olli builds under -Werror; one real run of `PiperSpeech` with real Piper (3 sentences, 9.8 s total, no backup used). NOT done: full olli run with Piper; the voice heard through olli; first-sentence delay inside olli not measured; model reload per sentence (a long-lived Piper process would cut ~1 s - not built).
- Pre-existing, not touched: `TextToSpeech` (espeak) leaves `/tmp/tts_*.wav` files behind (two from today, ~4 MB).

## 2026-12-24 - a task script could not be stopped at a pause (fix written + helper tested; consult_expert switched off; NOT built, NOT committed)

- Found: `pause()` (`command_wait_enter`, tools_task_script.cpp) only looked for Enter, so typing `stop` then Enter was just "continue" and the run went on to the next command; nothing else in the task runner reacts to a typed word. Seen on 12-23 in the resume_process run (stop/exit/bye typed over and over while the evaluation and cover letter kept appearing).
- Fix: new `is_stop_word()` (stringthings.cpp: stop, quit, exit, cancel; any case, trailing . ! ? allowed) and `command_wait_enter` ends the task ("TASK STOPPED") when the typed line is one of those. Test: `source/tests/stringthings_test.sh` (also covers `tts_hold_point`). TASK_LANGUAGE.md updated.
- Cause of the resume_process runaway, found in the 12-24 debug log: inside the task, the model kept calling `consult_expert` (the task's PURPOSE line says "You are a professional career consultant and ghostwriter"), and each specialist could call it again - 12 specialist instances in about 7 minutes, ~37 model replies. Not the second-guess review. Decision: `consult_expert` switched OFF for now (TOOL_DELEGATOR registration under `#if 0` in `populate_default_tools()`, ai_root.cpp; TOOLS.md notes it). A tool-list guard (no consult_expert for specialists / task scripts) was written, then dropped by the user's choice. To bring the tool back: restore the line, ideally with such a guard.
- Earlier guess, now wrong: why resume_process ran about 3 times (its output files hold three copies, `file_append` adds each run). A running script holds the main loop, so the second-guess review does not tick during it; it can start after the script ends, on olli's last reply, and may re-run the task - a guess, the debug log of that run is gone. Next time: copy `debug_full_history.txt` before any restart.
- The task language has no "overwrite file" command (only `file_append`), so resume_process.task cannot be changed to avoid growing its output files without adding one.

## 2026-12-24 - one settings file per profile (built, tested, run live on claude and ron: works; installed to ~/olli)

- Olli's own settings (not the standalone tools') now live in `<profile>/settings.json`: `ai_backend`, `tool_web_search_apiKey` (where they were), plus new sections `keys`/`gemini`, `info` (was `info_settings.json`), `tts`/`piper` (was `tts_piper.json`), `tts`/`google` (was `tts_google.json`). New `source/profile_settings.{h,cpp}`, test `source/tests/profile_settings_test.sh`.
- Decisions (the user's): nothing stripped, old keys stay; one file even though it is saved at exit; no live reload; an "essential backup" in case a save is damaged. So: a save changes only the caller's keys, writes temp + rename, keeps the previous good file as `settings.json.bak` and an unreadable one as `settings.json.damaged`; a start-up with a damaged file uses the `.bak`; owner-only permissions; old files copied in once where a section is missing and left in place (a section that exists wins).
- Edited: `Settings::load_settings/save_settings` (helper_olli.cpp), `load_info_settings` (tools_info.cpp), `PIPER_VOICE_CONFIG::load`, `GOOGLE_VOICE_CONFIG::load`, `load_gemini_key` (gemini_system.cpp), the backend-switch key check (tools.cpp), `GoogleSpeech::load_key`; CMakeLists; Piper/Google tests (their config now goes in a `settings.json` section).
- Checked on a scratch copy of ron's real files: info, Piper and the key are imported; `tts_google.json.off` is not; `ai_backend` and the web key are untouched.
- Live check 2026-12-24: claude started from build/olli, imported info + piper, saved cleanly at exit, second start imported nothing; ron started the same way (imported info, piper and the key; gemini_key.txt matches), 600 permissions on both files. A Gemini chat turn after the key moved was not separately confirmed (Google was returning 503 "high demand" at the time, which also shows the key was accepted).
- Comments and docs that named the old files were updated (README, AI_BACKENDS.md, TOOLS.md, build/SETUP.txt, install_piper.sh, header comments); `protected_slots.h` now lists slot -7. The standalone tools were left alone on purpose (hue, presence, subcon, mail, mcp_bridge, outside_ai, clock).
- To do later, by hand: the old files in each profile (`info_settings.json`, `tts_piper.json`, `tts_google.json.off`, `gemini_key.txt`) are no longer read by anything - move them aside once a few restarts have gone well. `settings.json` is then the only copy of the key.
- Gotcha: the Gemini key now exists in `settings.json` AND `gemini_key.txt` after the import; `settings.json` wins, so a key fixed only in the txt file is ignored.

## 2026-12-24 - the remember list: subcon keeps `remember_list.txt`, olli carries it in history slot -7 (built, tested, and run live on ron: works)

- Design agreed with the user (file the user can edit; `!` lines are theirs; subcon fills it from saved reminders and from the user's own chat words; a guess needs a second sighting in a later run; reminders with no date last 14 days; no "add from chat" tool - the user wants a universal file-edit tool someday). Documented in README.md ("The remember list") and tools/subcon/README.md.
- Subcon: new `remember_list.{hpp,cpp}` (rules, pure), `remember_driver.{hpp,cpp}` (gathers input, one model call, writes the list), `get_remember_list` tool, three optional settings, a one-line `idle()` in `reasoner.hpp`, the driver's `tick` in the main loop. Olli: `remember_list.h` (pure) + `run_remember_list()` in `sidetrack.cpp`.
- Tests that pass: `tools/subcon/tests/remember_test.cpp`, `remember_driver_test.cpp` (real worker + fake Ollama), `test_remember_tool.py` (scratch copy of the real subcon + fake olli + fake Ollama, first run included), `source/tests/remember_list_test.cpp`; `sidetrack.cpp` syntax-checked with the project's flags. Built and installed into `~/olli` (the install step was missed at first: the start script runs the copies in `~/olli`, not the build folders).
- Left out on purpose: layer 3 (dates in the Notes collection - long free-form documents with made-up dates); a private-looking-text filter was ADDED (not in the first design).
- Live on ron 2026-12-24: subcon loaded the driver at 07:55, the first run at 07:57 added one line from a saved reminder ("the secret word is teacup", until 2027-01-06) and asked the model about 32 bytes of the user's words (nothing added); olli installed slot -7 with that one item at 08:01. Not yet seen: the model adding items from real chat, the second-sighting promotion, olli using an item in a reply.
- Found: that reminder came from a test script, not the user - `system_test.task` line 257 said "Remember this: the secret word is teacup." and olli saved it as a note (twice, 11:07 and 11:20 on 12-23). The line now reads "For this test only: the secret word is teacup. Do not save it anywhere, just say OK." (ron's copy, backup in `scripts_replaced/`, and `sample_scripts/`). The privacy filter does not block "secret word"; the user chose to leave it that way.
- To check on a restart: `subcon_log.txt` for `remember:` lines, olli's debug log for `sidetrack-remember`.
- Not done: `protected_slots.h`'s comment still lists -1..-6 (a comment only; -7 is in `remember_list.h`).
