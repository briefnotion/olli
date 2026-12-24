# The task language, version 2

A `.task` file whose header has `LANGUAGE: 2` is written in this language. (It is
the only language: the original `[MARKER]` one was retired on 2026-12-22, and a
script without the line is stopped with an error when it runs. Where scripts are
kept, their header and files folder are in [AUTOMATIONS.md](AUTOMATIONS.md).) It
runs in the task runner (`source/tools_task_runner.cpp`) and its state machine
(`source/tools_task_script.cpp`); a line is read by `source/tools_task_parse.cpp`.

The point of the new language: what a script knows is held in **variables**, not
in the model's memory, and every call to the model is a named command.

```
NAME: dog name
PURPOSE: You are a friendly narrator. Reply in one sentence.
DIRECTORY: dog_name
LANGUAGE: 2
---
label again
dog = ask_user("What is the dog's name?")
if (dog is "a believable name for a dog")
    true: to_ai("Say something nice about a dog named " + dog + ".")
    false: to_ai("Say that is a weird name for a dog.")
    maybe: goto again
```

## The shape of a script

- The header is the same as before (`NAME`, `PURPOSE`, `DIRECTORY`,
  `DELAY_TOOL_RETURNS`) plus `LANGUAGE: 2`, then a line with `---`.
- One statement per line. A statement can't be split over lines.
- `//` starts a comment, outside of quotes. Blank lines are ignored.
- Text is written in `"quotes"`. Inside them: `\n` new line, `\t` tab, `\"` a
  quote, `\\` a backslash. Anything else after a backslash is an error.
- Text is joined with `+`: `"Hello " + name + "!"`.
- Every variable is a string. A variable is set the first time it is assigned and
  can be set again. Using one before it is set stops the script. Variables
  belong to one run of one task: a task started with `run()` has its own.
- A number appears only as a literal argument, such as the `30` in
  `ask_user("...", 30)`.
- Words of the language can't be variable, label or sub names: `if is true maybe
  false label goto sub end call return` and every function name.

A line the parser can't read stops the script with a `SCRIPT ERROR` that says
why and shows the line. Nothing is checked before the script runs, so an error
appears when the script reaches the line.

## Talking

| Command | What it does |
|---|---|
| `to_user("text")` | Shows the text on screen. Not in the history. |
| `to_history("text")` | Shows the text, and adds it to the history as the assistant's own words. No model call. |
| `to_ai("text")` | Sends the text as a user turn. The model answers, and both go to screen and history. Tools work as in an ordinary chat. |
| `x = to_ai("text")` | The same, and the reply is also kept in `x`. |
| `x = ask_user("question")` | Shows the question, waits for a typed answer and returns it. The question goes into the history as an assistant message, the answer as a user message. |
| `x = ask_user("question", 30)` | The same, but after 30 seconds without an answer it gives `""`. (`x =` may be left off if the answer isn't needed.) |
| `x = ask_ai("text")` | A quiet question. The model sees the history so far, but neither the question nor the answer is added to it, nothing is shown, and tools are off. The reply is returned. |

`to_ai` and `ask_ai` differ on purpose: `to_ai` is part of the conversation,
`ask_ai` is a private question about it.

## Deciding

```
if (a is "a strong yes")
    true: goto work_a_plan
    maybe: goto sort_answer
    false: goto find_another_solution
```

- `if (a is "description")` - the model judges the text `a` against the
  description and answers **true**, **false** or **maybe**. It sees only those
  two texts, never the history, so the description has to carry the meaning (a
  bare "no" can't be judged without knowing what it answered). The question and
  answer are not kept anywhere.
- `if (a == "text")` - exact match, no model call. Gives only true or false, so a
  `maybe:` line under it is an error.
- **Put the question in front of the answer.** The judge never sees the question
  the answer belongs to, so a bare answer is hard to judge: on qwen3:8b "stairs"
  against "going up the stairs" came back maybe, "no, I am busy" against "saying
  they are here" came back maybe, and a reply of just "4" was not recognised as the
  answer to 2 + 2. Build the judged text first, then judge it:

  ```
  said = "A person is asked: are you there? They answer: \"" + answer + "\""
  if (said is "the person says they are here")
  ```

  With the question in, plain choices were judged right nearly every time.
- The judge is a small local model reading two short texts, so it is best at plain
  cases ("No way" is not "a strong yes"). It can be fooled by a text that gives
  orders to the model, and it tends to call a hedged answer ("I guess so, maybe")
  a plain no. Use `==` where an exact answer will do.
- Both sides can be any text: a variable, a string, or pieces joined with `+`.
- Under the `if` come the branch lines `true:`, `maybe:` and `false:`, in any
  order, each followed by **one** statement: an assignment, a function call,
  `goto`, `call` or `return`. For anything longer, `call` a sub. A comment may
  stand between them. A branch that isn't there means the script carries on with
  the first line after the branches.
- A branch line with no `if` above it is an error.

## Moving around

| Command | What it does |
|---|---|
| `label name` | A place to jump to. Does nothing by itself. A label name may be used once. |
| `goto name` | Jumps to the label. |
| `sub name` ... `end sub` | A block of lines that only runs when called. When the script reaches `sub` by itself, it skips to after `end sub`. Subs can't be written inside subs. |
| `call name` | Runs the sub, then carries on with the line after the `call`. Subs may call other subs, and themselves. At most 16 calls can be open at once. |
| `return` | Leaves the sub early. |
| `run("task name")` | Runs another task to the end, then carries on. Up to 4 tasks deep. |
| `stop()` | Ends the script. |
| `pause()` | Waits for Enter. If the line typed before Enter is only `stop`, `quit`, `exit` or `cancel` (any case, a trailing `.` `!` `?` allowed), the task ends there instead of going on. |
| `wait_for_result()` | Waits up to 30 seconds for the tool call the line before started (see `DELAY_TOOL_RETURNS`). |

## Files and settings

| Command | What it does |
|---|---|
| `x = file_in("name")` | The text of the file `files/<DIRECTORY>/name` in the profile, or `""` if there is no such file. Test with `if (x == "")`. |
| `file_append("name", text)` | Adds the text to the end of that file. Nothing is put between entries. |
| `keyboard_input("on")` | Turns the keyboard on or off for the script's run (`"on"` / `"off"`). |
| `tts_output("on")` | Turns speech on or off. |
| `echo_input("on")` | Does nothing now: the `INPUT:` line printed before each `to_ai` was switched off (2026-12-23). The command is still accepted, so old scripts keep running. |

File names are cut down to a single name (no folders), as with `[FILE_IN]`.

## Safety limits

A script that loops can use a lot of model requests. One run is stopped with a
`SCRIPT ERROR` after **1000** `goto` jumps or **300** requests to the model
(`to_ai`, `ask_ai` and each `is`). The numbers are `MAX_GOTO_JUMPS` and
`MAX_MODEL_CALLS` in `source/tools_task_script.cpp`.

A reply that is cut off (the connection drops, the request fails, or you
interrupt it) also stops the script, as it does in the original language.

## Not in this language

`[ASK:30,sub]` (a timeout that calls a sub): use `ask_user("...", 30)` and test
for `""`. `[IF]` judging the story so far: write the thing to judge into the text,
or use `ask_ai`. `[PRINT]` is `to_user`. A plain line is `to_ai`.

## Converting a script

All the sample scripts are converted and in `sample_scripts/` (`print_test`,
`fitter_status`, `leaving_home`, `welcome_home`, `branch_test`, `resume_process`,
`lighthouse_adventure`, `haunted_lighthouse`, `wellness_check`, `system_test`). The
old `[IF]` judged "what the model just said" from the history; in this language the
text to judge is written out (`x = to_ai(...)`, or `x = ask_ai("...")` to ask about
the history without adding to it), and the question goes in front of it, as above.
Branches hold one statement, so a branch that needs more lines calls a sub or goes to
a label.
