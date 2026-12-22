# Automations (Task Runner)

`run_automation_task` matches a spoken intent to a named script loaded from
disk. Scripts are plain `.task` files under a profile's own
`scripts/` directory (`~/olli_files_<name>/scripts/*.task`,
`TASK_SIMPLE_MANAGER::load_all_task` in `source/tools_helper.cpp`) - reloaded
fresh on every `run_automation_task` call, so adding, editing, or removing a
`.task` file takes effect immediately, no restart needed.

The language scripts are written in - variables, `ask_user(...)`,
`if (x is "...")`, `goto`, subs - is described in
[TASK_LANGUAGE.md](TASK_LANGUAGE.md). **The original `[MARKER]` language was
retired on 2026-12-22** (its code is kept switched off, under `#if 0`, in
`source/tools_task_script.cpp`; the old documentation is in git history). A
script with no `LANGUAGE: 2` header line is stopped when it runs, with an error
that says so.

A `.task` file looks like:

```
NAME: system test
PURPOSE: This is a series of a few simple questions to check responses.
DIRECTORY: system_test
DELAY_TOOL_RETURNS: true
LANGUAGE: 2
---
to_ai("what time is it?")
wait_for_result()
dog = ask_user("What is a name for a dog?")
pause()
to_ai("Announce the system test is complete.")
```

## The header

- `NAME:` - what `run_automation_task` matches the spoken intent against. Give a
  task a name that does not echo a tool's name: "subcon check in" was confused with
  the subcon tool by the main chat. Keep two similar tasks' names unlike each other:
  with `lighthouse adventure` and `lighthouse adventure 2` the model dropped the "2"
  and ran the wrong script.
- `PURPOSE:` - the system prompt the script's own background instance runs under.
- `DIRECTORY:` - the task's folder name (see below). Optional; `NAME:` is used if
  it is missing.
- `DELAY_TOOL_RETURNS:` - optional, `true` by default, see below.
- `LANGUAGE: 2` - required.
- `---` ends the header.

## When a tool's answer is narrated

`DELAY_TOOL_RETURNS` controls when a remote tool's answer (a clock, a light,
anything not answered directly by the model) actually gets narrated. With the
default, `true`, every such answer is held until the whole script finishes, then
reported all at once, right before the final completion summary - so a
background timer firing midway through a long script doesn't interrupt whatever
command happens to be running with an out-of-context announcement. If a
specific line's answer matters immediately (e.g. "what time is it?" as an actual
question the script needs answered now), follow that line with
`wait_for_result()`: it pauses the script until that line's own tool call
answers, narrates it right there, then continues; only that one command's answer
jumps the queue, everything else still waits for the end. `wait_for_result()`
only makes sense after a line that calls a *remote* tool (clock/lights/etc.) -
a plain question or a built-in tool (like `web_search`) already answers inline.

## The task's files folder

Every task gets its own folder under the profile's `files/` directory -
`~/olli_files_<name>/files/<dir>/`, where `<dir>` is the `.task` file's own
`DIRECTORY:` name if it set one, or its `NAME:` otherwise (either way, run
through a sanitizer that strips `/`/`\` and swaps spaces for underscores, so
it can never point outside that folder). `file_in` and `file_append` read and
write flat filenames confined to that one folder; nothing else on disk is
reachable from a script. Unlike the task's other scratch directory (created
only when `DIRECTORY:` is set, and deleted once the script finishes), this one is
never cleaned up - anything a script writes there via `file_append` stays for as
long as you want it to, across runs. `file_in` of a file that isn't there gives
`""`; test for it with `if (x == "")` and ask for the text with `ask_user` (see
`sample_scripts/resume_process.task`).

## Sample scripts

`sample_scripts/` in this repo has `system test`, `process resume`, `print test`,
`branch test`, `lighthouse adventure`, `haunted lighthouse`, `wellness check`,
`welcome home`, `leaving home` and the original creative one, `fitter status`. Copy
whichever ones you want into a profile's own `scripts/` directory to use them.

- `wellness_check.task` uses the timed `ask_user`, `if ... is`, subs and the subcon
  tools together: it counts the notes waiting (`count_subcon_notes`) and ends if
  there are none, otherwise asks "Are you there?" (a minute, once more, then gives
  up), and on a yes offers to run the subcon update. It needs
  [`tools/subcon`](tools/subcon/README.md) running with the count tool; without it
  the script ends at the first step, every time.
- `lighthouse_adventure.task` is a small playable example: a text adventure three
  choices deep with seven endings, built from `ask_user`, `if ... is` and `goto`.
- `haunted_lighthouse.task` is the same story rebuilt with subs: one sub per room
  and per ending, a "maybe" at the door or the stairs asks again by calling itself,
  and every ending finishes with `stop()`. It has five endings.
- Both lighthouse scripts show how to write the questions the judge answers (see
  "Put the question in front of the answer" in TASK_LANGUAGE.md): what the player
  was asked goes into the judged text, and the question is asked in the positive
  ("did the player go down into the cellar?" was judged correctly every time; the
  turned-around question was not).
