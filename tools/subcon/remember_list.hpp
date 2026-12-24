// REMEMBER LIST - the pure half of subcon's "things to remember" list (2026-12-24). No network, no model, no threads, no
// clock of its own (today is always passed in) - so every rule here is tested on its own, see tests/remember_test.cpp.
//
// The list is a plain text file, <profile folder>/subcon/remember_list.txt, one item per line:
//
//     ! Prefers short answers.                              <- starts with "!": the USER's line. Subcon never changes or drops it.
//     reminder | until 2026-12-30 | Dentist Thursday 2 pm   <- kind | until DATE | text
//     preference | Likes cyan                               <- kind | text (no expiry)
//     Some plain sentence                                   <- kind "note", no expiry
//
// Kinds: reminder, preference, project, fact, note. A line "until D" is active through the day D and gone the day after.
// Lines starting with "#" and empty lines are ignored (the header written on top is only a help for whoever opens the file).
//
// Olli never reads the file: it asks subcon's get_remember_list tool, which answers from active_items() below.
//
// Who writes what: subcon's curation (remember_driver.*) fills the list from two places - the user's saved reminders
// (Olli_Remembers, no model) and the user's own words in the chat log (a model proposes, code verifies - the quote it gives
// must really occur in what the user said). The user may edit the file at any time; the next run reads it again first.

#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace remember {

constexpr size_t MAX_LINES = 12;          // the whole list, the user's lines included
constexpr size_t MAX_TEXT_BYTES = 160;    // one item's text
constexpr int REMINDER_DEFAULT_DAYS = 14; // a reminder with no date of its own lives this long
constexpr size_t MAX_ANSWER_BYTES = 1400; // what get_remember_list hands olli, at most
constexpr int CANDIDATE_KEEP_DAYS = 30;   // a guess seen only once is forgotten after this long
constexpr size_t MAX_CANDIDATES = 30;

struct LINE {
    std::string kind = "note";   // reminder | preference | project | fact | note
    std::string until;           // "YYYY-MM-DD" or ""
    std::string text;
    bool mine = false;           // the user's own line ("!") - never changed by subcon
};

// --- dates (all "YYYY-MM-DD", compared as text) ---------------------------------------------------------------------
bool valid_date(const std::string& date);
std::string add_days(const std::string& date, int days);   // "" if date is not valid
std::string today_string(int64_t unix_now);                // local date

// --- the file ---------------------------------------------------------------------------------------------------------
std::vector<LINE> parse_list(const std::string& file_text);
std::string render_line(const LINE& line);
std::string render_list(const std::vector<LINE>& lines);   // with the help header

// One line of text for the list: control characters out, spaces collapsed, " | " out (it separates the fields),
// cut to MAX_TEXT_BYTES on a character boundary.
std::string clean_text(const std::string& text, size_t max_bytes = MAX_TEXT_BYTES);

bool expired(const LINE& line, const std::string& today);
size_t drop_expired(std::vector<LINE>& lines, const std::string& today);   // returns how many were removed

// Keeps the list to MAX_LINES by dropping the oldest of subcon's own lines (the front of the file). The user's lines
// are never dropped. Returns how many were removed.
size_t enforce_cap(std::vector<LINE>& lines);

// What olli is told: each active line as one short sentence ("reminder, until 2026-12-30: Dentist ..."), skipping expired
// ones, cut to MAX_ANSWER_BYTES in total. This is the get_remember_list answer's "items".
std::vector<std::string> active_items(const std::vector<LINE>& lines, const std::string& today);

// --- keeping private things out -------------------------------------------------------------------------------------
// True for text that looks like a secret (password, PIN, card or account number, key...) or contains a run of six or more
// digits. Such an item is never added, whatever the model says: the list goes into every prompt, and to Google when
// olli runs on Gemini.
bool looks_sensitive(const std::string& text);

// --- layer 1: the user's saved reminders (Olli_Remembers), no model -------------------------------------------------
struct NOTE {
    std::string text;    // what the user said (the original words), or the note's title when those are missing
    std::string saved;   // "YYYY-MM-DD"
    std::string about;   // "YYYY-MM-DD" or ""
};
bool parse_note_file(const std::string& content, NOTE& out);
// A reminder line for the note, or false if it is already over (or private). About in the future/today: active through that
// day. Otherwise (no date, or a day that has passed): REMINDER_DEFAULT_DAYS after the day it was saved.
bool reminder_from_note(const NOTE& note, const std::string& today, LINE& out);

// --- layer 2: the user's words in the chat log ------------------------------------------------------------------------
// The text the user typed in a stretch of chat log: every block that starts with "<label>: " (until the next speaker line
// - "Olli: " or the label again), the label removed, blocks joined with newlines. Olli's own words never come through.
std::string extract_user_text(const std::string& chat_log_text, const std::string& user_label);

// Lower case, everything but a-z and 0-9 turned to single spaces. "Dentist's  2pm!" -> "dentist s 2pm".
std::string normalize(const std::string& text);
// Does the quote really occur in the source (compared by normalize(), whole words only)? Too short a quote (under 8
// normalized characters) never counts - it proves nothing.
bool quote_in_text(const std::string& quote, const std::string& source);
// Do two item texts say the same thing (one contains the other, or most of their words are shared)?
bool similar_text(const std::string& a, const std::string& b);

// A guess seen once. It becomes a real line when a LATER run proposes it again (the user said it a second time).
struct CANDIDATE {
    LINE line;
    int64_t first_seen = 0;   // unix seconds
    uint64_t run = 0;         // the run that last proposed it
};

struct STATE {
    std::vector<std::string> processed_notes;   // Olli_Remembers files already turned into lines (never again, even if the user deletes the line)
    std::vector<CANDIDATE> candidates;
    uint64_t run_counter = 0;
    int64_t last_run = 0;                        // unix seconds
    // The live chat_log.txt: which file it was (device:inode - olli archives it by renaming, so the archived copy has the same id)
    // and how many bytes of it were read. After an olli restart chat_log.txt is a new file with a new id.
    std::string live_file_id;
    uint64_t live_offset = 0;
};
nlohmann::json state_to_json(const STATE& state);
STATE state_from_json(const nlohmann::json& j);   // anything unreadable gives defaults, never throws

// The model call. numbered: the list as shown to the model.
extern const nlohmann::json ANSWER_FORMAT;
std::string build_prompt(const std::vector<LINE>& lines, const std::string& user_text, const std::string& today, const std::string& weekday);

struct APPLY_COUNTS { int added = 0, updated = 0, dropped = 0, candidates = 0, rejected = 0; };

// Applies the model's answer to the list. Every add/update/drop needs a quote that really occurs in user_text (see
// quote_in_text); sensitive text and bad numbers are rejected; an add that is not "explicit" waits as a candidate until a
// later run proposes it again. `run` is this run's number (STATE::run_counter after incrementing). Each decision is passed
// to `say` ("added: ...", "rejected: ... - why") for the log.
APPLY_COUNTS apply_answer(std::vector<LINE>& lines, STATE& state, const nlohmann::json& answer, const std::string& user_text,
                          const std::string& today, int64_t now_unix, const std::function<void(const std::string&)>& say);

}  // namespace remember
