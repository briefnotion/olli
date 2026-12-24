// Tests for remember_list.* (the pure half of subcon's remember list). Build and run:
//   g++ -std=c++17 -Wall -Wextra -Werror -I../../../../json/include -I.. -o /tmp/remember_test remember_test.cpp ../remember_list.cpp && /tmp/remember_test

#include "remember_list.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace remember;
using json = nlohmann::json;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

static std::vector<std::string> said;
static void say(const std::string& s) { said.push_back(s); }

int main()
{
    // --- dates ---
    CHECK(valid_date("2026-12-24"));
    CHECK(!valid_date("2026-02-30"));
    CHECK(valid_date("2028-02-29"));
    CHECK(!valid_date("2027-02-29"));
    CHECK(!valid_date("26-12-24"));
    CHECK(!valid_date("2026/12/24"));
    CHECK(add_days("2026-12-24", 14) == "2027-01-07");
    CHECK(add_days("2026-02-27", 2) == "2026-03-01");
    CHECK(add_days("2028-02-28", 1) == "2028-02-29");
    CHECK(add_days("nonsense", 1).empty());
    CHECK(today_string(1798200000).size() == 10);

    // --- the file: parse and render ---
    const std::string file =
        "# header\n"
        "\n"
        "! Prefers short answers.\n"
        "reminder | until 2026-12-30 | Dentist Thursday 2 pm\n"
        "preference | Likes cyan\n"
        "Some plain sentence\n"
        "reminder | until not-a-date | Odd line\n"
        "! project | until 2027-01-01 | Mine with a date\n";
    std::vector<LINE> lines = parse_list(file);
    CHECK(lines.size() == 6);
    CHECK(lines[0].mine && lines[0].kind == "note" && lines[0].text == "Prefers short answers.");
    CHECK(lines[1].kind == "reminder" && lines[1].until == "2026-12-30" && lines[1].text == "Dentist Thursday 2 pm" && !lines[1].mine);
    CHECK(lines[2].kind == "preference" && lines[2].until.empty() && lines[2].text == "Likes cyan");
    CHECK(lines[3].kind == "note" && lines[3].text == "Some plain sentence");
    CHECK(lines[4].kind == "note" && lines[4].text.find("Odd line") != std::string::npos);   // a bad date: the whole line is plain text
    CHECK(lines[5].mine && lines[5].kind == "project" && lines[5].until == "2027-01-01");
    // Render then parse gives the same lines.
    const std::vector<LINE> again = parse_list(render_list(lines));
    CHECK(again.size() == lines.size());
    for (size_t i = 0; i < again.size() && i < lines.size(); ++i) {
        CHECK(again[i].kind == lines[i].kind);
        CHECK(again[i].until == lines[i].until);
        CHECK(again[i].text == lines[i].text);
        CHECK(again[i].mine == lines[i].mine);
    }
    CHECK(render_list({}).find('\n') != std::string::npos);   // header only
    CHECK(parse_list(render_list({})).empty());

    // --- clean_text ---
    CHECK(clean_text("  a \t b\n c  ") == "a b c");
    CHECK(clean_text("a | b") == "a / b");
    CHECK(clean_text(std::string(500, 'x')).size() == MAX_TEXT_BYTES);
    {
        std::string text(MAX_TEXT_BYTES - 1, 'x');
        text += "\xC3\xA9\xC3\xA9";   // two two-byte characters straddling the limit
        const std::string cut = clean_text(text);
        CHECK(cut.size() <= MAX_TEXT_BYTES);
        CHECK(cut.size() == MAX_TEXT_BYTES - 1);   // the half character is gone, not left dangling
    }

    // --- expiry ---
    {
        std::vector<LINE> l = parse_list(file);
        CHECK(!expired(l[1], "2026-12-30"));    // active through the day itself
        CHECK(expired(l[1], "2026-12-31"));
        CHECK(drop_expired(l, "2026-12-31") == 1);   // only the dentist line: the user's dated line stays
        CHECK(l.size() == 5);
        CHECK(drop_expired(l, "2030-01-01") == 0);   // "mine" never dropped
        std::vector<std::string> items = active_items(l, "2030-01-01");
        bool mine_with_date_listed = false;
        for (const std::string& i : items) if (i.find("Mine with a date") != std::string::npos) mine_with_date_listed = true;
        CHECK(!mine_with_date_listed);   // expired lines are not told to olli, even the user's
    }

    // --- cap: oldest of subcon's own go first, the user's never ---
    {
        std::vector<LINE> l;
        LINE mine; mine.mine = true; mine.text = "keep me";
        l.push_back(mine);
        for (int i = 0; i < 14; ++i) { LINE x; x.kind = "fact"; x.text = "item " + std::to_string(i); l.push_back(x); }
        CHECK(enforce_cap(l) == 3);
        CHECK(l.size() == MAX_LINES);
        CHECK(l[0].mine);
        CHECK(l[1].text == "item 3");
        std::vector<LINE> only_mine;
        for (int i = 0; i < 15; ++i) { LINE x; x.mine = true; x.text = "m" + std::to_string(i); only_mine.push_back(x); }
        CHECK(enforce_cap(only_mine) == 0);
        CHECK(only_mine.size() == 15);
    }

    // --- what olli is told ---
    {
        std::vector<LINE> l = parse_list("reminder | until 2026-12-30 | Dentist\npreference | Likes cyan\nPlain one\n");
        const std::vector<std::string> items = active_items(l, "2026-12-24");
        CHECK(items.size() == 3);
        CHECK(items[0] == "reminder, until 2026-12-30: Dentist");
        CHECK(items[1] == "preference: Likes cyan");
        CHECK(items[2] == "Plain one");
        std::vector<LINE> many;
        for (int i = 0; i < 40; ++i) { LINE x; x.kind = "fact"; x.text = std::string(150, 'a' + (i % 26)); many.push_back(x); }
        size_t total = 0;
        for (const std::string& s : active_items(many, "2026-12-24")) total += s.size();
        CHECK(total <= MAX_ANSWER_BYTES);
    }

    // --- private things ---
    CHECK(looks_sensitive("My password is hunter2"));
    CHECK(looks_sensitive("the pin code for the shed"));
    CHECK(looks_sensitive("card number 4111111111111111"));
    CHECK(looks_sensitive("call 5551234 now"));     // seven digits in a row
    CHECK(!looks_sensitive("Dentist Thursday 2 pm"));
    CHECK(!looks_sensitive("Likes cyan"));
    CHECK(!looks_sensitive("Birthday is 1971-01-19"));   // digits are broken up by dashes

    // --- layer 1: saved reminders ---
    {
        NOTE note;
        const std::string with_future =
            "Remembered note: dentist thursday\nSaved: 2026-12-20 09:00 (Sunday)\nAbout: 2026-12-30 (Wednesday)\n"
            "Context (olli's wording): The user has a dentist visit.\n\nremind me about the dentist on Thursday\n";
        CHECK(parse_note_file(with_future, note));
        CHECK(note.saved == "2026-12-20" && note.about == "2026-12-30");
        CHECK(note.text == "remind me about the dentist on Thursday");
        LINE out;
        CHECK(reminder_from_note(note, "2026-12-24", out));
        CHECK(out.kind == "reminder" && out.until == "2026-12-30");
        CHECK(reminder_from_note(note, "2026-12-30", out) && out.until == "2026-12-30");   // still the day itself
        CHECK(!reminder_from_note(note, "2027-01-30", out));   // About passed and Saved + 14 passed too

        // About in the past: Saved + 14 days.
        const std::string past =
            "Remembered note: today was the mid term\nSaved: 2026-12-20 06:54 (Sunday)\nAbout: 2026-12-20 (Sunday)\n"
            "Context (olli's wording): x\n\ntoday was the mid term elections\n";
        CHECK(parse_note_file(past, note));
        CHECK(reminder_from_note(note, "2026-12-24", out) && out.until == "2027-01-03");
        CHECK(!reminder_from_note(note, "2027-01-04", out));

        // No About line at all.
        const std::string undated = "Remembered note: x\nSaved: 2026-12-22 06:54 (Tuesday)\nContext (olli's wording): y\n\nbuy oil in spring\n";
        CHECK(parse_note_file(undated, note));
        CHECK(note.about.empty());
        CHECK(reminder_from_note(note, "2026-12-24", out) && out.until == "2027-01-05");

        // Private note: never a line.
        const std::string secret = "Remembered note: x\nSaved: 2026-12-22 06:54 (Tuesday)\n\nmy pin code for the shed is 12345678\n";
        CHECK(parse_note_file(secret, note));
        CHECK(!reminder_from_note(note, "2026-12-24", out));

        CHECK(!parse_note_file("garbage with no header", note));
    }

    // --- layer 2: the user's words ---
    {
        const std::string log =
            "Olli: \n\nRon: you there?\nOlli: Always jacked in.\nPotential Outcomes:\n- Ronald could win\n\n"
            "Ron: I prefer short answers.\nand also that I like cyan\nOlli: \nSure thing.\n\nRon: turn off the lights\nOlli: done\n";
        const std::string user = extract_user_text(log, "Ron");
        CHECK(user == "you there?\nI prefer short answers.\nand also that I like cyan\nturn off the lights");
        CHECK(user.find("Always jacked in") == std::string::npos);
        CHECK(user.find("Potential Outcomes") == std::string::npos);
        CHECK(extract_user_text("Olli: hi\n", "Ron").empty());
    }

    // --- quotes and similarity ---
    CHECK(normalize("Dentist's  2pm!") == "dentist s 2pm");
    CHECK(quote_in_text("I prefer SHORT answers", "ok. i prefer short answers, thanks"));
    CHECK(!quote_in_text("I prefer long answers", "i prefer short answers"));
    CHECK(!quote_in_text("short", "short"));                         // too short to prove anything
    CHECK(!quote_in_text("prefer short ans", "i prefer short answers"));   // must be whole words
    CHECK(similar_text("Likes cyan", "likes  Cyan!"));
    CHECK(similar_text("Dentist appointment Thursday 2 pm", "Dentist appointment Thursday 2 pm at the clinic"));
    CHECK(!similar_text("Likes cyan", "Dentist Thursday"));
    CHECK(!similar_text("", "x"));

    // --- state round trip and bad input ---
    {
        STATE s;
        s.processed_notes = {"a.txt", "b.txt"};
        s.run_counter = 7; s.last_run = 12345; s.live_file_id = "64769:26509683"; s.live_offset = 99;
        CANDIDATE c; c.line.kind = "preference"; c.line.text = "Likes cyan"; c.first_seen = 100; c.run = 6;
        s.candidates.push_back(c);
        const STATE back = state_from_json(state_to_json(s));
        CHECK(back.processed_notes == s.processed_notes && back.run_counter == 7 && back.last_run == 12345);
        CHECK(back.live_file_id == "64769:26509683" && back.live_offset == 99);
        CHECK(back.candidates.size() == 1 && back.candidates[0].line.text == "Likes cyan" && back.candidates[0].run == 6);
        CHECK(state_from_json(json("not an object")).run_counter == 0);
        CHECK(state_from_json(json::parse(R"({"run_counter":"x","candidates":[1,{"kind":"bogus","text":"t"}],"processed_notes":[1,"ok"]})")).processed_notes.size() == 1);
    }

    // --- the prompt carries what it must ---
    {
        std::vector<LINE> l = parse_list("! Prefers short answers.\nreminder | until 2026-12-30 | Dentist\n");
        const std::string p = build_prompt(l, "I like cyan", "2026-12-24", "Thursday");
        CHECK(p.find("Today is 2026-12-24 (Thursday)") != std::string::npos);
        CHECK(p.find("1. [reminder until 2026-12-30] Dentist") != std::string::npos);
        CHECK(p.find("! Prefers short answers.") != std::string::npos);
        CHECK(p.find("<<<\nI like cyan\n>>>") != std::string::npos);
        CHECK(ANSWER_FORMAT.at("required").size() == 3);
    }

    // --- applying the model's answer ---
    const int64_t now = 1798000000;
    const std::string today = "2026-12-24";
    {
        std::vector<LINE> l = parse_list("! Prefers short answers.\nreminder | until 2026-12-30 | Dentist Thursday 2 pm\npreference | Likes cyan\n");
        STATE state; state.run_counter = 1;
        const std::string user = "I prefer window seats when I fly. remember that my truck is a Ford. the dentist thing got cancelled. also my favorite is magenta now";
        said.clear();

        // numbers count only subcon's own lines: 1 = dentist, 2 = cyan.
        json answer = json::parse(R"({
          "add": [
            {"kind":"fact","text":"Drives a Ford truck","until":"","quote":"remember that my truck is a Ford","explicit":true},
            {"kind":"preference","text":"Prefers window seats","until":"","quote":"I prefer window seats when I fly","explicit":false},
            {"kind":"fact","text":"Has a pilot license","until":"","quote":"I am a pilot with a license","explicit":true},
            {"kind":"fact","text":"Card number 4111111111111111","until":"","quote":"remember that my truck is a Ford","explicit":true}
          ],
          "update": [{"number":2,"text":"Favorite colour is magenta","until":"","quote":"my favorite is magenta now"}],
          "drop": [{"number":1,"quote":"the dentist thing got cancelled"}, {"number":9,"quote":"the dentist thing got cancelled"}]
        })");
        APPLY_COUNTS c = apply_answer(l, state, answer, user, today, now, say);
        CHECK(c.added == 1);        // only the Ford truck
        CHECK(c.candidates == 1);   // window seats waits for a second sighting
        CHECK(c.updated == 1);
        CHECK(c.dropped == 1);
        CHECK(c.rejected == 3);     // bad quote, private text, no such number
        CHECK(l.size() == 3);       // mine, the updated cyan line, the Ford truck
        CHECK(l[0].mine);
        CHECK(l[1].text == "Favorite colour is magenta");
        CHECK(l[2].text == "Drives a Ford truck");
        CHECK(state.candidates.size() == 1);

        // The same guess again in the SAME run changes nothing.
        answer = json::parse(R"({"add":[{"kind":"preference","text":"Prefers window seats","until":"","quote":"I prefer window seats when I fly","explicit":false}],"update":[],"drop":[]})");
        c = apply_answer(l, state, answer, user, today, now, say);
        CHECK(c.added == 0 && c.candidates == 0 && l.size() == 3);

        // In a LATER run it becomes a real line.
        state.run_counter = 2;
        c = apply_answer(l, state, answer, "I prefer window seats when I fly, again", today, now + 7200, say);
        CHECK(c.added == 1 && l.size() == 4 && l[3].text == "Prefers window seats");
        CHECK(state.candidates.empty());

        // Already on the list: nothing added, not an error.
        c = apply_answer(l, state, answer, user, today, now + 9000, say);
        CHECK(c.added == 0 && c.rejected == 0 && l.size() == 4);
    }
    {
        // The user's own lines cannot be targeted: with only "mine" lines there is nothing to number.
        std::vector<LINE> l = parse_list("! Prefers short answers.\n");
        STATE state; state.run_counter = 1;
        json answer = json::parse(R"({"add":[],"update":[{"number":1,"text":"x y z","until":"","quote":"prefers short answers"}],"drop":[{"number":1,"quote":"prefers short answers"}]})");
        const APPLY_COUNTS c = apply_answer(l, state, answer, "prefers short answers", today, now, say);
        CHECK(c.updated == 0 && c.dropped == 0 && c.rejected == 2);
        CHECK(l.size() == 1 && l[0].text == "Prefers short answers.");
    }
    {
        // Reminders get a date: the model's, or 14 days; a past or silly date is not used.
        std::vector<LINE> l;
        STATE state; state.run_counter = 1;
        const std::string user = "remember to renew the license on 2027-02-01 and also to call mom someday and also my cat vet is 2020-01-01";
        json answer = json::parse(R"({"add":[
            {"kind":"reminder","text":"Renew license","until":"2027-02-01","quote":"remember to renew the license on 2027-02-01","explicit":true},
            {"kind":"reminder","text":"Call mom","until":"","quote":"also to call mom someday","explicit":true},
            {"kind":"reminder","text":"Cat vet","until":"2020-01-01","quote":"my cat vet is 2020-01-01","explicit":true}],"update":[],"drop":[]})");
        apply_answer(l, state, answer, user, today, now, say);
        CHECK(l.size() == 3);
        CHECK(l[0].until == "2027-02-01");
        CHECK(l[1].until == "2027-01-07");
        CHECK(l[2].until == "2027-01-07");
    }
    {
        // Old guesses are forgotten; a junk answer changes nothing; the cap trims subcon's oldest.
        STATE state; state.run_counter = 5;
        CANDIDATE old; old.line.kind = "fact"; old.line.text = "Old guess"; old.first_seen = now - 40 * 86400; old.run = 1;
        state.candidates.push_back(old);
        std::vector<LINE> l;
        apply_answer(l, state, json::parse(R"({"add":[],"update":[],"drop":[]})"), "nothing here", today, now, say);
        CHECK(state.candidates.empty());
        CHECK(apply_answer(l, state, json("junk"), "x", today, now, say).added == 0);
        CHECK(apply_answer(l, state, json::parse(R"({"add":"not a list"})"), "x", today, now, say).added == 0);

        for (size_t i = 0; i < MAX_LINES; ++i) { LINE x; x.kind = "fact"; x.text = "old fact number " + std::to_string(i * 7); l.push_back(x); }
        json add = json::parse(R"({"add":[{"kind":"fact","text":"Brand new thing about boats","until":"","quote":"boats are my thing now","explicit":true}],"update":[],"drop":[]})");
        apply_answer(l, state, add, "boats are my thing now", today, now, say);
        CHECK(l.size() == MAX_LINES);
        CHECK(l.back().text == "Brand new thing about boats");
        CHECK(l.front().text == "old fact number 7");
    }

    if (failures == 0) std::printf("remember_test: all ok\n");
    return failures == 0 ? 0 : 1;
}
