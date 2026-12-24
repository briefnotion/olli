#include "remember_list.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <set>
#include <sstream>

using json = nlohmann::json;

namespace remember {

namespace {

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(const std::string& s, const std::string& prefix)
{
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::vector<std::string> split_on(const std::string& s, const std::string& separator)
{
    std::vector<std::string> parts;
    size_t from = 0;
    while (true) {
        size_t at = s.find(separator, from);
        if (at == std::string::npos) { parts.push_back(s.substr(from)); break; }
        parts.push_back(s.substr(from, at - from));
        from = at + separator.size();
    }
    return parts;
}

bool is_kind(const std::string& s)
{
    return s == "reminder" || s == "preference" || s == "project" || s == "fact" || s == "note";
}

// Days since 1970-01-01 for a calendar date, and back (Howard Hinnant's civil-date algorithms).
long days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long>(doe) - 719468;
}

void civil_from_days(long z, int& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
}

bool until_spec(const std::string& s, std::string& date)
{
    const std::string t = trim(s);
    if (!starts_with(t, "until ")) return false;
    date = trim(t.substr(6));
    return valid_date(date);
}

// A short string field of a JSON object, or "" if it is missing or not a string.
std::string field(const json& object, const char* key)
{
    if (!object.is_object() || !object.contains(key) || !object[key].is_string()) return "";
    return object[key].get<std::string>();
}

std::set<std::string> words_of(const std::string& normalized)
{
    std::set<std::string> words;
    std::istringstream in(normalized);
    std::string word;
    while (in >> word) words.insert(word);
    return words;
}

}  // namespace

// --- dates -------------------------------------------------------------------------------------------------------------

bool valid_date(const std::string& date)
{
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') return false;
    for (size_t i = 0; i < 10; ++i) {
        if (i == 4 || i == 7) continue;
        if (!std::isdigit(static_cast<unsigned char>(date[i]))) return false;
    }
    const int year = std::stoi(date.substr(0, 4));
    const int month = std::stoi(date.substr(5, 2));
    const int day = std::stoi(date.substr(8, 2));
    if (year < 2000 || year > 2100 || month < 1 || month > 12 || day < 1) return false;
    static const int days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int limit = days_in_month[month - 1];
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (month == 2 && leap) limit = 29;
    return day <= limit;
}

std::string add_days(const std::string& date, int days)
{
    if (!valid_date(date)) return "";
    const long base = days_from_civil(std::stoi(date.substr(0, 4)), static_cast<unsigned>(std::stoi(date.substr(5, 2))),
                                      static_cast<unsigned>(std::stoi(date.substr(8, 2))));
    int y; unsigned m, d;
    civil_from_days(base + days, y, m, d);
    char buffer[48];
    std::snprintf(buffer, sizeof buffer, "%04d-%02u-%02u", y, m, d);
    return buffer;
}

std::string today_string(int64_t unix_now)
{
    const std::time_t t = static_cast<std::time_t>(unix_now);
    std::tm local{};
    localtime_r(&t, &local);
    char buffer[48];
    std::snprintf(buffer, sizeof buffer, "%04d-%02d-%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
    return buffer;
}

// --- the file ---------------------------------------------------------------------------------------------------------

std::string clean_text(const std::string& text, size_t max_bytes)
{
    std::string out;
    bool last_space = true;   // also trims the front
    for (unsigned char c : text) {
        char put = static_cast<char>(c);
        if (c < 0x20 || c == 0x7f) put = ' ';
        if (put == '|') put = '/';
        if (put == ' ') {
            if (last_space) continue;
            last_space = true;
        } else {
            last_space = false;
        }
        out += put;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() > max_bytes) {
        out.resize(max_bytes);
        // Do not leave half of a multi-byte character at the end.
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
        if (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0xC0) out.pop_back();
        while (!out.empty() && out.back() == ' ') out.pop_back();
    }
    return out;
}

std::vector<LINE> parse_list(const std::string& file_text)
{
    std::vector<LINE> lines;
    std::istringstream in(file_text);
    std::string raw;
    while (std::getline(in, raw)) {
        std::string s = trim(raw);
        if (s.empty() || s[0] == '#') continue;
        LINE line;
        if (s[0] == '!') {
            line.mine = true;
            s = trim(s.substr(1));
            if (s.empty()) continue;
        }
        const std::vector<std::string> parts = split_on(s, " | ");
        std::string date;
        std::string text = s;
        if (parts.size() == 3 && is_kind(trim(parts[0])) && until_spec(parts[1], date)) {
            line.kind = trim(parts[0]);
            line.until = date;
            text = parts[2];
        } else if (parts.size() == 2 && is_kind(trim(parts[0]))) {
            line.kind = trim(parts[0]);
            text = parts[1];
        }
        // The user's own lines keep more room than subcon's.
        line.text = clean_text(text, line.mine ? 400 : MAX_TEXT_BYTES);
        if (line.text.empty()) continue;
        lines.push_back(line);
    }
    return lines;
}

std::string render_line(const LINE& line)
{
    std::string out = line.mine ? "! " : "";
    if (line.kind == "note" && line.until.empty()) return out + line.text;
    out += line.kind;
    if (!line.until.empty()) out += " | until " + line.until;
    return out + " | " + line.text;
}

std::string render_list(const std::vector<LINE>& lines)
{
    std::string out =
        "# Things olli keeps in mind. Subcon writes this file; you can edit it any time.\n"
        "# A line starting with ! is yours: subcon never changes or removes it.\n"
        "# Other lines look like:  kind | until YYYY-MM-DD | text   or   kind | text   or just text.\n"
        "# Kinds: reminder, preference, project, fact. A dated line is dropped the day after its date.\n"
        "# Comment lines like these are rewritten by subcon, so keep your own notes in lines starting with ! instead.\n"
        "# The list is kept to " + std::to_string(MAX_LINES) + " lines; when it is full the oldest of subcon's lines goes first.\n";
    for (const LINE& line : lines) out += render_line(line) + "\n";
    return out;
}

bool expired(const LINE& line, const std::string& today)
{
    return !line.until.empty() && line.until < today;
}

size_t drop_expired(std::vector<LINE>& lines, const std::string& today)
{
    const size_t before = lines.size();
    lines.erase(std::remove_if(lines.begin(), lines.end(), [&](const LINE& l) { return !l.mine && expired(l, today); }), lines.end());
    return before - lines.size();
}

size_t enforce_cap(std::vector<LINE>& lines)
{
    size_t removed = 0;
    while (lines.size() > MAX_LINES) {
        auto oldest = std::find_if(lines.begin(), lines.end(), [](const LINE& l) { return !l.mine; });
        if (oldest == lines.end()) break;   // only the user's lines are left: never touched
        lines.erase(oldest);
        ++removed;
    }
    return removed;
}

std::vector<std::string> active_items(const std::vector<LINE>& lines, const std::string& today)
{
    std::vector<std::string> items;
    size_t bytes = 0;
    for (const LINE& line : lines) {
        if (expired(line, today)) continue;
        std::string item;
        if (line.kind == "note" && line.until.empty()) {
            item = line.text;
        } else {
            item = line.kind;
            if (!line.until.empty()) item += ", until " + line.until;
            item += ": " + line.text;
        }
        if (bytes + item.size() > MAX_ANSWER_BYTES) break;
        bytes += item.size();
        items.push_back(item);
    }
    return items;
}

// --- private things -----------------------------------------------------------------------------------------------------

bool looks_sensitive(const std::string& text)
{
    const std::string t = lower(text);
    static const char* const words[] = {
        "password", "passcode", "passwd", "pin code", "pin number", "my pin", "pin is", "ssn", "social security",
        "credit card", "debit card", "card number", "account number", "routing number", "api key", "secret key",
        "private key", "token", "cvv", "login is"};
    for (const char* word : words)
        if (t.find(word) != std::string::npos) return true;
    int run = 0;
    for (unsigned char c : t) {
        run = std::isdigit(c) ? run + 1 : 0;
        if (run >= 6) return true;
    }
    return false;
}

// --- layer 1 ------------------------------------------------------------------------------------------------------------

bool parse_note_file(const std::string& content, NOTE& out)
{
    out = NOTE{};
    std::string title;
    std::istringstream in(content);
    std::string raw;
    while (std::getline(in, raw)) {
        if (raw.empty()) break;   // the header block ends at the first empty line
        if (starts_with(raw, "Remembered note:")) title = trim(raw.substr(16));
        else if (starts_with(raw, "Saved: ") && raw.size() >= 17) out.saved = raw.substr(7, 10);
        else if (starts_with(raw, "About: ") && raw.size() >= 17) out.about = raw.substr(7, 10);
    }
    if (!valid_date(out.saved)) return false;
    if (!out.about.empty() && !valid_date(out.about)) out.about.clear();

    // The user's original words follow the header block.
    std::string rest;
    const size_t gap = content.find("\n\n");
    if (gap != std::string::npos) rest = content.substr(gap + 2);
    out.text = clean_text(rest);
    if (out.text.empty()) out.text = clean_text(title);
    return !out.text.empty();
}

bool reminder_from_note(const NOTE& note, const std::string& today, LINE& out)
{
    if (note.text.empty() || looks_sensitive(note.text)) return false;
    std::string until;
    if (!note.about.empty() && note.about >= today) until = note.about;
    else until = add_days(note.saved, REMINDER_DEFAULT_DAYS);
    if (until.empty() || until < today) return false;
    out = LINE{};
    out.kind = "reminder";
    out.until = until;
    out.text = clean_text(note.text);
    return !out.text.empty();
}

// --- layer 2 ------------------------------------------------------------------------------------------------------------

std::string extract_user_text(const std::string& chat_log_text, const std::string& user_label)
{
    const std::string user_prefix = user_label + ": ";
    std::string out;
    bool in_user_block = false;
    std::istringstream in(chat_log_text);
    std::string line;
    while (std::getline(in, line)) {
        if (starts_with(line, user_prefix)) {
            in_user_block = true;
            line = line.substr(user_prefix.size());
        } else if (starts_with(line, "Olli: ") || line == "Olli:") {
            in_user_block = false;
            continue;
        } else if (!in_user_block) {
            continue;
        }
        line = trim(line);
        if (line.empty()) continue;
        if (!out.empty()) out += "\n";
        out += line;
    }
    return out;
}

std::string normalize(const std::string& text)
{
    std::string out;
    bool last_space = true;
    for (unsigned char c : text) {
        const bool keep = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z');
        if (keep) {
            out += static_cast<char>(std::tolower(c));
            last_space = false;
        } else if (!last_space) {
            out += ' ';
            last_space = true;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool quote_in_text(const std::string& quote, const std::string& source)
{
    const std::string wanted = normalize(quote);
    if (wanted.size() < 8) return false;
    const std::string haystack = " " + normalize(source) + " ";
    return haystack.find(" " + wanted + " ") != std::string::npos;
}

bool similar_text(const std::string& a, const std::string& b)
{
    const std::string na = normalize(a), nb = normalize(b);
    if (na.empty() || nb.empty()) return false;
    if (na == nb) return true;
    const std::string& shorter = na.size() <= nb.size() ? na : nb;
    const std::string& longer = na.size() <= nb.size() ? nb : na;
    if (shorter.size() >= 12 && (" " + longer + " ").find(" " + shorter + " ") != std::string::npos) return true;
    const std::set<std::string> wa = words_of(na), wb = words_of(nb);
    size_t shared = 0;
    for (const std::string& w : wa)
        if (wb.count(w)) ++shared;
    const size_t all = wa.size() + wb.size() - shared;
    return all > 0 && static_cast<double>(shared) / static_cast<double>(all) >= 0.6;
}

// --- state ----------------------------------------------------------------------------------------------------------------

json state_to_json(const STATE& state)
{
    json j = json::object();
    j["processed_notes"] = state.processed_notes;
    j["run_counter"] = state.run_counter;
    j["last_run"] = state.last_run;
    j["live_file_id"] = state.live_file_id;
    j["live_offset"] = state.live_offset;
    json candidates = json::array();
    for (const CANDIDATE& c : state.candidates) {
        candidates.push_back({{"kind", c.line.kind}, {"until", c.line.until}, {"text", c.line.text},
                              {"first_seen", c.first_seen}, {"run", c.run}});
    }
    j["candidates"] = candidates;
    return j;
}

STATE state_from_json(const json& j)
{
    STATE state;
    try {
        if (!j.is_object()) return state;
        if (j.contains("processed_notes") && j["processed_notes"].is_array())
            for (const json& n : j["processed_notes"])
                if (n.is_string()) state.processed_notes.push_back(n.get<std::string>());
        if (j.contains("run_counter") && j["run_counter"].is_number_unsigned()) state.run_counter = j["run_counter"].get<uint64_t>();
        if (j.contains("last_run") && j["last_run"].is_number_integer()) state.last_run = j["last_run"].get<int64_t>();
        state.live_file_id = field(j, "live_file_id");
        if (j.contains("live_offset") && j["live_offset"].is_number_unsigned()) state.live_offset = j["live_offset"].get<uint64_t>();
        if (j.contains("candidates") && j["candidates"].is_array()) {
            for (const json& c : j["candidates"]) {
                if (!c.is_object()) continue;
                CANDIDATE candidate;
                candidate.line.kind = field(c, "kind");
                candidate.line.until = field(c, "until");
                candidate.line.text = field(c, "text");
                if (!is_kind(candidate.line.kind) || candidate.line.text.empty()) continue;
                if (c.contains("first_seen") && c["first_seen"].is_number_integer()) candidate.first_seen = c["first_seen"].get<int64_t>();
                if (c.contains("run") && c["run"].is_number_unsigned()) candidate.run = c["run"].get<uint64_t>();
                state.candidates.push_back(candidate);
            }
        }
    } catch (const std::exception&) {
        return STATE{};
    }
    return state;
}

// --- the model call -------------------------------------------------------------------------------------------------------

const json ANSWER_FORMAT = json::parse(R"({
  "type": "object",
  "properties": {
    "add": {"type": "array", "items": {"type": "object", "properties": {
        "kind": {"type": "string", "enum": ["reminder", "preference", "project", "fact"]},
        "text": {"type": "string"},
        "until": {"type": "string"},
        "quote": {"type": "string"},
        "explicit": {"type": "boolean"}},
      "required": ["kind", "text", "until", "quote", "explicit"]}},
    "update": {"type": "array", "items": {"type": "object", "properties": {
        "number": {"type": "integer"},
        "text": {"type": "string"},
        "until": {"type": "string"},
        "quote": {"type": "string"}},
      "required": ["number", "text", "until", "quote"]}},
    "drop": {"type": "array", "items": {"type": "object", "properties": {
        "number": {"type": "integer"},
        "quote": {"type": "string"}},
      "required": ["number", "quote"]}}
  },
  "required": ["add", "update", "drop"]
})");

std::string build_prompt(const std::vector<LINE>& lines, const std::string& user_text, const std::string& today, const std::string& weekday)
{
    std::string numbered;
    int n = 0;
    for (const LINE& line : lines) {
        if (line.mine) {
            numbered += "! " + line.text + "   (the user's own line: never repeat or change it)\n";
        } else {
            ++n;
            numbered += std::to_string(n) + ". [" + line.kind + (line.until.empty() ? "" : " until " + line.until) + "] " + line.text + "\n";
        }
    }
    if (numbered.empty()) numbered = "(empty)\n";

    return "You keep a short list of things worth remembering about the user, for an assistant named Olli. "
           "Today is " + today + " (" + weekday + ").\n\n"
           "The list now:\n" + numbered + "\n"
           "What the user said since you last looked (their own words only):\n<<<\n" + user_text + "\n>>>\n\n"
           "Decide what, if anything, is worth adding to the list.\n"
           "- Keep: appointments and dates (kind reminder), preferences and likes or dislikes (preference), projects they are "
           "working on (project), and lasting facts about their life (fact).\n"
           "- Skip: routine device actions (lights on or off, timers, the time), questions to the assistant, small talk, anything "
           "about the assistant itself, and anything private (passwords, PINs, account or card numbers, keys).\n"
           "- \"text\": one short line about the user, at most 15 words, for example \"Dentist appointment Thursday 2 pm\".\n"
           "- \"quote\": the user's exact words from above that show it, copied letter for letter. Every add, update and drop needs one.\n"
           "- \"explicit\": true only when the user plainly asked to remember it or stated it as a fact about themselves "
           "(\"I prefer...\", \"remember that...\"). false when you are only guessing from what they said.\n"
           "- \"until\": a date as YYYY-MM-DD only for something that happens on one day; work out words like \"Thursday\" or "
           "\"tomorrow\" from today's date above. Otherwise an empty string.\n"
           "- \"update\" changes a numbered item the user has just corrected. \"drop\" removes a numbered item the user says is done "
           "or no longer true. Use the item's number.\n"
           "- If nothing is worth keeping, return three empty lists. That is the right answer most of the time.\n"
           "Answer in JSON only.";
}

APPLY_COUNTS apply_answer(std::vector<LINE>& lines, STATE& state, const json& answer, const std::string& user_text,
                          const std::string& today, int64_t now_unix, const std::function<void(const std::string&)>& say)
{
    APPLY_COUNTS counts;
    if (!answer.is_object()) return counts;
    constexpr size_t MAX_EACH = 5;

    // The numbered view the model saw: subcon's own lines, in file order.
    std::vector<size_t> numbered;
    for (size_t i = 0; i < lines.size(); ++i)
        if (!lines[i].mine) numbered.push_back(i);

    auto items_of = [&](const char* key) {
        std::vector<json> items;
        if (answer.contains(key) && answer[key].is_array())
            for (const json& item : answer[key])
                if (item.is_object() && items.size() < MAX_EACH) items.push_back(item);
        return items;
    };
    auto reject = [&](const std::string& what, const std::string& why) {
        ++counts.rejected;
        say("rejected: " + what + " - " + why);
    };
    auto line_for_number = [&](const json& item, size_t& index) {
        if (!item.contains("number") || !item["number"].is_number_integer()) return false;
        const long long number = item["number"].get<long long>();
        if (number < 1 || static_cast<size_t>(number) > numbered.size()) return false;
        index = numbered[static_cast<size_t>(number) - 1];
        return true;
    };
    auto good_until = [&](const std::string& date) {
        return valid_date(date) && date >= today && date <= add_days(today, 400);
    };

    std::vector<bool> to_drop(lines.size(), false);

    for (const json& item : items_of("drop")) {
        size_t index = 0;
        const std::string quote = field(item, "quote");
        if (!line_for_number(item, index)) { reject("drop", "no such item number"); continue; }
        if (!quote_in_text(quote, user_text)) { reject("drop of \"" + lines[index].text + "\"", "the quote is not in what the user said"); continue; }
        to_drop[index] = true;
        ++counts.dropped;
        say("dropped: " + lines[index].text + "  (quote: " + quote + ")");
    }

    for (const json& item : items_of("update")) {
        size_t index = 0;
        const std::string quote = field(item, "quote");
        const std::string text = clean_text(field(item, "text"));
        if (!line_for_number(item, index)) { reject("update", "no such item number"); continue; }
        if (to_drop[index]) continue;
        if (text.empty() || looks_sensitive(text)) { reject("update to \"" + text + "\"", "empty or looks private"); continue; }
        if (!quote_in_text(quote, user_text)) { reject("update to \"" + text + "\"", "the quote is not in what the user said"); continue; }
        say("updated: " + lines[index].text + "  ->  " + text + "  (quote: " + quote + ")");
        lines[index].text = text;
        const std::string until = field(item, "until");
        if (good_until(until)) lines[index].until = until;
        ++counts.updated;
    }

    // Remove the dropped ones before adding, so the new lines go to the end.
    {
        std::vector<LINE> kept;
        for (size_t i = 0; i < lines.size(); ++i)
            if (!to_drop[i]) kept.push_back(lines[i]);
        lines.swap(kept);
    }

    // Guesses from long ago are forgotten.
    const int64_t keep_after = now_unix - static_cast<int64_t>(CANDIDATE_KEEP_DAYS) * 86400;
    state.candidates.erase(std::remove_if(state.candidates.begin(), state.candidates.end(),
                                          [&](const CANDIDATE& c) { return c.first_seen < keep_after; }),
                           state.candidates.end());

    for (const json& item : items_of("add")) {
        LINE line;
        line.kind = field(item, "kind");
        line.text = clean_text(field(item, "text"));
        const std::string quote = field(item, "quote");
        const std::string until = field(item, "until");
        const bool explicit_ask = item.contains("explicit") && item["explicit"].is_boolean() && item["explicit"].get<bool>();

        if (line.kind != "reminder" && line.kind != "preference" && line.kind != "project" && line.kind != "fact") { reject("add", "unknown kind"); continue; }
        if (line.text.empty()) { reject("add", "empty text"); continue; }
        if (looks_sensitive(line.text)) { reject("add \"" + line.text + "\"", "looks private"); continue; }
        if (!quote_in_text(quote, user_text)) { reject("add \"" + line.text + "\"", "the quote is not in what the user said"); continue; }

        if (good_until(until)) line.until = until;
        else if (line.kind == "reminder") line.until = add_days(today, REMINDER_DEFAULT_DAYS);

        bool known = false;
        for (const LINE& existing : lines)
            if (similar_text(existing.text, line.text)) { known = true; break; }
        if (known) { say("already on the list: " + line.text); continue; }

        if (explicit_ask) {
            lines.push_back(line);
            ++counts.added;
            say("added: " + render_line(line) + "  (quote: " + quote + ")");
            continue;
        }

        // A guess: it needs a second sighting in a later run.
        auto seen = std::find_if(state.candidates.begin(), state.candidates.end(),
                                 [&](const CANDIDATE& c) { return similar_text(c.line.text, line.text); });
        if (seen == state.candidates.end()) {
            CANDIDATE candidate;
            candidate.line = line;
            candidate.first_seen = now_unix;
            candidate.run = state.run_counter;
            state.candidates.push_back(candidate);
            ++counts.candidates;
            say("noted as a guess, waiting for a second time: " + line.text);
        } else if (seen->run == state.run_counter) {
            // The same sighting proposed twice in one run is still one sighting.
        } else {
            lines.push_back(line);
            state.candidates.erase(seen);
            ++counts.added;
            say("added (seen a second time): " + render_line(line) + "  (quote: " + quote + ")");
        }
    }
    while (state.candidates.size() > MAX_CANDIDATES) state.candidates.erase(state.candidates.begin());

    const size_t trimmed = enforce_cap(lines);
    if (trimmed > 0) say("list full: dropped the " + std::to_string(trimmed) + " oldest of subcon's own line(s)");
    return counts;
}

}  // namespace remember
