# Subcon services for remote tools (Judge built, Tell not)

How any remote tool gets help from subcon's AI without subcon learning anything
about that tool. Agreed 2026-12-26, first wanted by `mail/`. The messages
themselves are in [`PROTOCOL.md`](PROTOCOL.md). **Judge** is in the code
(`subcon/subcon_services.*`, first used by `mail/`); **Tell** is not.

## Rules for any program

1. **The tool owns its subject**: its data, the user's rules for it, its records.
2. **Subcon owns thinking and timing** and has no code for any particular tool.
3. **They talk only through the shared message format.** No shared files and no
   private side channels.
4. **The tool keeps an item until it gets an answer**, so nothing is lost when
   subcon or its model is off or busy. Asking again must be harmless.
5. **Each works without the other.** A tool without subcon still does its basic
   job; subcon without the tool is unaffected.
6. **Outside text is not trusted.** When judging it the AI gets no tools and can
   only pick from the answers the tool allows. It is never treated as
   instructions.
7. **Requests are limited** in size and rate, so one tool cannot swamp subcon.

## The two services

| Service | The tool sends | Subcon does |
|---|---|---|
| **Judge** | a request id, a question, some text, the allowed answers | asks its model and sends the id and one allowed answer back |
| **Tell** | a request id, what to say, how long it stays worth saying | waits until the user is home and free, then confirms the id was told |

"How long it stays worth saying" includes "until told" (mail wants that; subcon's
own notes expire after 18 hours).

Subcon still runs its own think cycle. These services only mean that, for a
tool's subject, it acts when asked, while still choosing the time.

## Judge, as built

The tool sends an `event` on its **subcon** link with an empty `message` and

```json
"var": {"name": "ai.judge", "value": "<the request, as JSON text>"}
```

The request is `{"id", "question", "text", "answers", "reply_tool"}`. Subcon
calls `reply_tool` with `{"id", "answer"}`.

- `reply_tool` must start with `subcon_reply_` and be registered on the subcon
  link only, so olli's model never sees it.
- Limits: 2 to 8 answers of up to 40 bytes, question 6000, text 12000, whole
  request 32768, 20 requests waiting.
- A refused request, a failed model call or a reply outside `answers` sends
  nothing back. The tool asks again later.
- One question at a time, only while the think cycle is idle.

## Still open: Tell

For now the mail tool announces important mail itself, through olli.

Subcon does **not** speak up on its own. Since 2026-10-29 its notes are pulled:
olli asks for them (`get_subcon_notes`), with no home check or quiet hours.
Building
Tell means giving subcon a way to speak first again, which needs a decision.
