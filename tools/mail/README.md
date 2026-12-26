# Mail - watch one Gmail inbox, tell you what matters

A remote tool for olli ([`../PROTOCOL.md`](../PROTOCOL.md)). It checks one Gmail
inbox, **read-only**: it runs your standing rules when mail arrives, answers
questions about new mail, and has subcon judge which mail is important.

## What you can say to olli

Two callable tools: `list_mail` (see "Asking about your mail") and
`set_mail_action`:

| You say | What happens |
|---|---|
| "when I get new email, tell me *You have mail!*" | olli says it, in character, when new mail arrives |
| "when mail comes in, blink the lights" | olli runs a prepared `set_hue_light` call |
| "when I get mail, blink the lights and tell me" | both |
| "stop telling me about email" / "do nothing" | the rule is cleared |
| "what happens when I get mail?" | olli reads the current rule back |

The rule is **standing**: it stays in force, across restarts, until you change or
clear it (a timer fires once; this does not). Setting a new rule replaces the old
one of the same kind (see "Two rules" below).

The action is chosen when you set the rule, in the same shape as
`set_timer`'s `on_expire_tool`/`on_expire_arguments`. An email can trigger it but
can never choose or change it.

## What it looks at, and what it never does

By default it keeps one connection to Gmail open (**IMAP IDLE**): it logs in,
opens the inbox read-only (`EXAMINE`) and waits for Gmail to say something
arrived, so you hear about new mail within seconds. The only commands it sends
are `LOGIN`, `EXAMINE INBOX`, `UID FETCH`, `IDLE`, `DONE` and `LOGOUT`. "New
mail" (for the standing rule) means the inbox's next-UID number went up.

Every 9 minutes it renews the wait, which also catches anything missed. If the
connection drops it reconnects after 30 s, backing off to 15 minutes; mail that
arrived meanwhile is noticed then. A rejected password is not retried for an
hour.

With `--poll-seconds N` it instead logs in every N seconds, looks, and logs out.

In both modes:

- of each new email it reads the sender, subject, arrival time and whether it has
  been read (`BODY.PEEK`, so nothing is marked as read). The body is fetched only
  to judge importance, and the standing rule's announcement contains none of this;
- it has no command that sends, moves, deletes or marks anything;
- TLS only, to `imap.gmail.com:993`, certificate and host name checked (the only
  override is a loopback test port used by the tests);
- all of it runs off the main thread, so a slow Gmail cannot stall the link to olli.

If olli is not reachable when mail arrives, the event waits and goes out once
olli is back (once, not repeatedly).

## Two rules: every email, or important ones

`set_mail_action` takes `when`: `any` (the default) or `important`. Each has its
own rule, so both can be set.

| You tell olli | Sets off on |
|---|---|
| "When I get new email, tell me" | every email, with no details |
| "When I get important mail, tell me" | mail judged important; names the sender and subject |
| "When I get important mail, blink the lights" | the same, running the light tool |

"Stop telling me about email" clears both. The important rule needs
`mail_rules.txt` and subcon (below), only fires for mail judged while it is set,
and fires at once, home or not, day or night. Announced mail counts as told.

## Asking about your mail

The tool keeps its own record of mail that arrives **after it starts recording**
and olli can ask it (`list_mail`):

| You ask | What is listed |
|---|---|
| "What's new in my mail?" | not read, and not yet told to you |
| "List all my mail" | everything recorded (up to 30 days; the newest 20 are shown) |

What is listed to you counts as told. Importance ("what important mail do I
have?") needs the rules below. Sender and subject then reach whatever model olli
uses, and its chat history.

### Importance

Write what matters to you in `<profile folder>/mail/mail_rules.txt`, one rule per
line. With that file there and subcon running, each new email is judged by
subcon's local model from its sender, subject and the start of its body (held in
memory, never saved). Without the file nothing is judged. To be told
without asking, set the important rule (above). See [`DESIGN.md`](DESIGN.md).

## Setup

1. Google account -> Security -> turn on **2-Step Verification**, then create an
   **App password** (Google shows it as four groups of four letters).
2. Run `./mail --set-password ron` (your olli profile) and type the Gmail address
   and the app password. The password is not shown. It is tried against Gmail
   first and saved only if the login works.

After that the tool starts without asking for anything.

**An app password gives full access to the mail** (read, delete, send). That
this tool only looks is a property of its code, not of the password. Revoke it
in the Google account if this machine is ever in doubt.

## Files (`<profile folder>/mail/`, all owner-only)

| File | Contents |
|---|---|
| `credentials.json` | the Gmail address |
| `password.cred` | the app password, encrypted with `systemd-creds` |
| `state.json` | last seen UIDNEXT/UIDVALIDITY, and whether an event is still waiting to go out |
| `mail_rules.txt` | what you count as important (you write it) |
| `rule.json`, `rule_important.json` | the two standing rules (absent = do nothing) |
| `records.json` | sender, subject and time of recorded mail, read / told / importance. **Not encrypted** |

**What the encryption covers.** `password.cred` is useless if copied to another
machine, into a backup, or read by another user. It does **not** protect against
a program running as you (it can ask `systemd-creds` to decrypt it too), and on a
machine without a TPM or disk encryption, not against someone who has the whole
disk. Needs systemd 256 or newer.

## Build and run

Needs OpenSSL development files (`libssl-dev`) and systemd 256 or newer.

```bash
cd tools/mail
make
./mail              # olli on this machine; [host] for another one
./mail --poll-seconds 600   # timed checks instead of IDLE
```

It is installed with the other tools by `build/install_to_home.sh`. Like the other
tools it connects to olli (47601) and to subcon's server (47603), and does not need
either to be running first.

## Not done yet

- Telling you important mail only when you are home, or holding it while you are
  away (subcon's **Tell** service in [`../SERVICES.md`](../SERVICES.md)). Today
  the important rule fires at once and counts the mail as told.
- Importance comes from a small local model, so expect some wrong calls; adjust
  `mail_rules.txt`.
- One inbox per profile.

Real Gmail: login, IDLE, `list_mail` and judging through subcon were confirmed on
2026-12-26. The important-mail rule and timed mode have been tested against fake
servers only.
