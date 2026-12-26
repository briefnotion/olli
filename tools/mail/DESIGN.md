# Mail: important-mail design (mostly built; see "Built" below)

Design notes from 2026-12-26. Expect it to change once we see what works.

**Built:** the record, `list_mail`, and judging through subcon (the flow below
up to the verdict).
**Telling the user** is done by the mail tool's own "important" rule, through
olli, with no home check or quiet hours. A subcon **Tell** service (step 4 of the
flow) would add those and is not built.

Without `mail_rules.txt` nothing is judged. The body is fetched when mail arrives
and held in memory only; after a restart, mail still waiting is judged on sender
and subject.

## Goal

When mail arrives, an AI decides whether it is important. If not, it is ignored.
If it is, the user is told when home, or it is queued until then. The user can
also ask olli about mail at any time.

Mail uses the general services in [`../SERVICES.md`](../SERVICES.md): subcon
gets no mail code.

## Who does what

| Part | Job | Does not |
|---|---|---|
| mail tool | watches Gmail, keeps its own records and the user's mail rules, words the question, answers questions about mail | run any AI |
| subcon | judges what it is asked, tells the user when the time is right | know anything about mail |
| olli | relays what subcon or the user asks for | change |

The existing olli rule (`set_mail_action`) stays. It is simply left cleared.

## The record

Kept by the mail tool in `<profile folder>/mail/`, owner-only, **not encrypted**
(the user's choice: nothing in it is very secret). Separate facts rather than one
status, so more can be added later. Unknown fields are kept when rewriting.

| Fact | Values |
|---|---|
| id | IMAP UID together with UIDVALIDITY |
| email | sender, subject, date received (the body is not kept) |
| importance | not judged, important, not important |
| announced | never, or the time the user was told |
| read in Gmail | yes, no |

Keep records for 30 days to start with.

## Flow

1. Mail sees new mail (IDLE) and records it as "not judged".
2. Mail sends subcon a **judge** request: the user's mail rules, the sender,
   subject and body, and the allowed answers (important, not important).
3. Subcon answers. Mail records the verdict.
4. For an important one, mail sends a **tell** request that stays until told.
5. Subcon tells the user when its usual conditions allow and confirms, and mail
   marks it announced.

A record stays "not judged" until a verdict arrives, and mail asks again later,
so nothing is lost when subcon or Ollama is off or busy.

## Questions the user can ask

| Asked | Records |
|---|---|
| "What important mail do I have?" | important, unread |
| "What important mail haven't I been told about?" | important, never announced |
| "List all my new email" | new to me |

Mail told to the user in an answer is marked announced too. If subcon is off,
listing still works; the mail shows as not judged.

## Commands

- `list_mail`: by importance, announced, read. Listing marks mail as told.
- `subcon_reply_mail_verdict`: subcon only; changes the record, never Gmail.
- A "told" reply for subcon: not built (it belongs to **Tell**).

## Reading Gmail

The judge uses sender, subject **and body**, so the tool would start reading
mail, which it never has. Keep the inbox opened with `EXAMINE` and fetch with
`BODY.PEEK[...]` and `FLAGS`, so nothing is marked as read. Cap how much of a
body is fetched, skip attachments, and decode encoded text. Fetch the body when
the question is sent and do not save it in the record.

"New to me" means the user has not been told about it, by announcement or by
asking, and has not read it in Gmail (the Gmail part is proposed).

## Scenarios

| Scenario | What happens |
|---|---|
| Not important | recorded, never announced |
| Important, home and free | told shortly after |
| Away, or quiet hours (22:00-07:00) | queued |
| Several waiting | one digest |
| Subcon or Ollama down | stays not judged, retried |
| Olli off | subcon holds it until olli is back |
| First start | old inbox mail is not judged |
| Read on the phone before being told | not announced (proposed) |

## Safety

Sender, subject and body are written by strangers. Bodies go only to subcon's
local model, not to olli. The judging step gets no tools and
answers only important or not. Olli must treat the text as quoted data, never as
instructions. When the user asks about mail, that text reaches whatever model
olli is using and its chat history.

## Open questions

- Is mail already read in Gmail still "new to me"? (proposed: no)
- Subcon drops notes not heard within 18 hours. Mail notes should not expire;
  confirm. (A "note" is a message subcon is holding until it can tell the user.)

## Mail rules

The user's own description of what counts as important, in a plain text file:
`<profile folder>/mail/mail_rules.txt`. The mail tool reads it each time it asks,
so edits take effect without a restart. Changing them by telling olli can come
later. Example:

```text
Anything from my family is important.
Bills and appointment changes are important.
Sales and newsletters never are.
```

## Code separation

Mail changes stay in `tools/mail/`. Subcon gets only the general services, built
once; name the functions and get agreement before editing them (see the
repository's `CLAUDE.md`).
