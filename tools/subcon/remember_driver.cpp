#include "remember_driver.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <sstream>
#include <system_error>

#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
using json = nlohmann::json;
using namespace remember;

namespace {

constexpr size_t CHAT_WINDOW_BYTES = 20000;    // how much raw chat log one run reads
constexpr size_t USER_TEXT_MAX_BYTES = 6000;   // how much of the user's own words go into the model call
constexpr uint64_t OUR_JOB_IDS = (1ULL << 60); // job ids from this class are all above this
constexpr int RETRY_AFTER_FAILURE_SECONDS = 1800;
constexpr int BACKLOG_SECONDS = 600;           // more chat log is waiting: come back sooner
constexpr int FIRST_RUN_DELAY_SECONDS = 120;
constexpr size_t MAX_PROCESSED_NOTES = 5000;

bool read_file(const fs::path& path, std::string& out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    out = buffer.str();
    return true;
}

// Which file this is: device and inode. olli archives chat_log.txt by renaming it, so the archived copy keeps the id and the
// new chat_log.txt gets a different one. "" if the file does not exist.
std::string file_id(const fs::path& path)
{
    struct stat info;
    if (stat(path.c_str(), &info) != 0) return "";
    return std::to_string(static_cast<unsigned long long>(info.st_dev)) + ":" + std::to_string(static_cast<unsigned long long>(info.st_ino));
}

// Temp file in the same folder, then a rename: a crash can never leave half a file.
bool write_atomic(const fs::path& path, const std::string& content)
{
    const fs::path temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << content;
        out.flush();
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(temp, path, ec);
    return !ec;
}

// The part of text from `from` that fits in `room` bytes, cut at a line end. A live file's last line may still be being
// written, so unless allow_partial a line without its newline is left for next time.
std::string cut_window(const std::string& text, uint64_t from, size_t room, bool allow_partial, uint64_t& end)
{
    end = from;
    if (from >= text.size() || room == 0) return "";
    uint64_t stop = std::min<uint64_t>(text.size(), from + room);
    const bool at_file_end = stop == text.size();
    if (!at_file_end || !allow_partial) {
        if (!(at_file_end && text.back() == '\n')) {
            const size_t newline = text.rfind('\n', static_cast<size_t>(stop - 1));
            if (newline == std::string::npos || newline < from) return "";   // one long unfinished line: wait
            stop = newline + 1;
        }
    }
    end = stop;
    return text.substr(static_cast<size_t>(from), static_cast<size_t>(stop - from));
}

std::string weekday_of(int64_t unix_now)
{
    const std::time_t t = static_cast<std::time_t>(unix_now);
    std::tm local{};
    localtime_r(&t, &local);
    char buffer[32];
    std::strftime(buffer, sizeof buffer, "%A", &local);
    return buffer;
}

std::string label_from_profile(const fs::path& profile)
{
    const std::string name = profile.filename().string();
    const std::string prefix = "olli_files_";
    if (name.size() <= prefix.size() || name.compare(0, prefix.size(), prefix) != 0) return "";
    std::string label = name.substr(prefix.size());
    label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
    return label;
}

}  // namespace

void SUBCON_REMEMBER::load(const fs::path& profile_dir, const fs::path& state_dir, int64_t now_unix)
{
    profile = profile_dir;
    list_file = state_dir / "remember_list.txt";
    state_file = state_dir / "remember_state.json";
    label = config.user_label.empty() ? label_from_profile(profile_dir) : config.user_label;
    state = STATE{};
    std::string text;
    if (read_file(state_file, text)) {
        try {
            state = state_from_json(json::parse(text));
        } catch (const std::exception& e) {
            log(std::string("remember: could not read remember_state.json (") + e.what() + ") - starting that over");
        }
    }
    job_id = 0;
    next_run_at = now_unix + FIRST_RUN_DELAY_SECONDS;
    is_loaded = true;
    log("remember: list file " + list_file.string() + (config.enabled ? (", user label \"" + label + "\"") : " (switched off in settings)"));
}

std::vector<LINE> SUBCON_REMEMBER::read_list() const
{
    std::string text;
    if (!read_file(list_file, text)) return {};
    return parse_list(text);
}

void SUBCON_REMEMBER::save_list(const std::vector<LINE>& lines)
{
    const std::string text = render_list(lines);
    std::string existing;
    if (read_file(list_file, existing) && existing == text) return;
    if (!write_atomic(list_file, text)) log("remember: could not write " + list_file.string());
}

void SUBCON_REMEMBER::save_state()
{
    if (!write_atomic(state_file, state_to_json(state).dump(1) + "\n")) log("remember: could not write " + state_file.string());
}

void SUBCON_REMEMBER::finish_run(int64_t now_unix, int next_in_seconds)
{
    state.last_run = now_unix;
    save_state();
    next_run_at = now_unix + next_in_seconds;
}

void SUBCON_REMEMBER::tick(int64_t now_unix, bool reasoner_idle)
{
    if (!is_loaded || !config.enabled || job_id != 0) return;
    if (now_unix < next_run_at) return;
    if (!reasoner_idle || worker.busy()) return;   // try again next tick
    run(now_unix);
}

bool SUBCON_REMEMBER::add_saved_reminders(std::vector<LINE>& lines, const std::string& today)
{
    const fs::path dir = profile / "collection" / "Olli_Remembers";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return false;

    std::vector<std::string> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".txt") names.push_back(entry.path().filename().string());
    }
    std::sort(names.begin(), names.end());

    bool changed = false;
    for (const std::string& name : names) {
        if (std::find(state.processed_notes.begin(), state.processed_notes.end(), name) != state.processed_notes.end()) continue;
        state.processed_notes.push_back(name);   // looked at once, whatever comes of it
        std::string content;
        NOTE note;
        LINE line;
        if (!read_file(dir / name, content) || !parse_note_file(content, note)) {
            log("remember: saved reminder " + name + " could not be read - skipped", true);
            continue;
        }
        if (!reminder_from_note(note, today, line)) continue;   // already over, or private
        bool known = false;
        for (const LINE& existing : lines)
            if (similar_text(existing.text, line.text)) { known = true; break; }
        if (known) continue;
        lines.push_back(line);
        changed = true;
        log("remember: added from saved reminder " + name + ": " + render_line(line));
    }
    if (state.processed_notes.size() > MAX_PROCESSED_NOTES)
        state.processed_notes.erase(state.processed_notes.begin(), state.processed_notes.end() - static_cast<long>(MAX_PROCESSED_NOTES));
    return changed;
}

SUBCON_REMEMBER::CHAT_TAKE SUBCON_REMEMBER::take_chat_text()
{
    CHAT_TAKE take;
    take.new_file_id = state.live_file_id;   // unchanged unless something below moves it
    take.new_offset = state.live_offset;
    if (label.empty()) return take;          // do not know how the user is named in the log

    const fs::path live_path = profile / "chat_log.txt";
    std::string live_text;
    read_file(live_path, live_text);
    const std::string id = file_id(live_path);

    // Where each part starts. The common case: the same file as last time, read on from where we stopped.
    uint64_t live_from = 0;
    std::string old_text;                    // the previous session's file, if olli was restarted since the last run
    bool have_old = false;
    if (!state.live_file_id.empty() && id == state.live_file_id) {
        live_from = state.live_offset <= live_text.size() ? state.live_offset : 0;
    } else if (!state.live_file_id.empty()) {
        // chat_log.txt is a different file now: olli archived the old one into chat_logs/ (a rename, so the id is the same).
        std::error_code ec;
        const fs::path archive_dir = profile / "chat_logs";
        const auto recent = fs::file_time_type::clock::now() - std::chrono::hours(24 * 3);
        if (fs::is_directory(archive_dir, ec)) {
            for (const fs::directory_entry& entry : fs::directory_iterator(archive_dir, ec)) {
                if (!entry.is_regular_file(ec) || entry.last_write_time(ec) < recent) continue;
                if (file_id(entry.path()) != state.live_file_id) continue;
                if (read_file(entry.path(), old_text)) { have_old = true; break; }
            }
        }
    }

    size_t room = CHAT_WINDOW_BYTES;
    std::string raw;
    bool old_finished = true;
    if (have_old) {
        uint64_t end = 0;
        const uint64_t from = state.live_offset <= old_text.size() ? state.live_offset : 0;
        raw += cut_window(old_text, from, room, true, end);
        room -= std::min(room, raw.size());
        if (from + CHAT_WINDOW_BYTES < old_text.size()) {
            old_finished = false;
            take.new_file_id = state.live_file_id;   // still inside the old file: keep pointing at it
            take.new_offset = end;
            take.more_waiting = true;
        }
    }
    if (old_finished) {
        uint64_t end = 0;
        raw += cut_window(live_text, live_from, room, false, end);
        take.new_file_id = id;
        take.new_offset = id.empty() ? 0 : end;
        if (live_from + room < live_text.size()) take.more_waiting = true;
    }

    take.user_text = extract_user_text(raw, label);
    if (take.user_text.size() > USER_TEXT_MAX_BYTES) {
        const size_t cut = take.user_text.rfind('\n', USER_TEXT_MAX_BYTES);
        take.user_text.resize(cut == std::string::npos ? USER_TEXT_MAX_BYTES : cut);
    }
    return take;
}

void SUBCON_REMEMBER::run(int64_t now_unix)
{
    const std::string today = today_string(now_unix);
    std::vector<LINE> lines = read_list();
    bool changed = !fs::exists(list_file);   // first run: make the file so there is something to open

    if (add_saved_reminders(lines, today)) changed = true;
    const size_t expired_count = drop_expired(lines, today);
    if (expired_count > 0) {
        changed = true;
        log("remember: " + std::to_string(expired_count) + " dated line(s) passed their day and were removed");
    }
    if (enforce_cap(lines) > 0) changed = true;

    CHAT_TAKE take = take_chat_text();
    if (!take.user_text.empty()) {
        if (changed) save_list(lines);
        save_state();   // the saved reminders are marked as seen

        JOB job;
        job.kind = JOB::CHAT;
        job.id = next_job_id++;
        job.settings = config.ollama;
        job.settings.think = false;   // a plain structured answer: no long reasoning for this job
        job.messages = json::array({{{"role", "user"}, {"content", build_prompt(lines, take.user_text, today, weekday_of(now_unix))}}});
        job.format = ANSWER_FORMAT;
        const uint64_t id = job.id;
        if (!worker.submit(std::move(job))) {
            log("remember: the worker was busy - trying again shortly", true);
            next_run_at = now_unix + 30;
            return;
        }
        job_id = id;
        job_take = std::move(take);
        job_today = today;
        log("remember: asking the model about " + std::to_string(job_take.user_text.size()) + " bytes of what the user said");
        return;
    }

    // Nothing new said: no model call. Move the cursor past whatever was read, write what changed, rest.
    state.live_file_id = take.new_file_id;
    state.live_offset = take.new_offset;
    if (changed) save_list(lines);
    log("remember: nothing new from the user - list has " + std::to_string(lines.size()) + " line(s)", true);
    finish_run(now_unix, take.more_waiting ? BACKLOG_SECONDS : config.interval_minutes * 60);
}

bool SUBCON_REMEMBER::on_job_result(JOB_RESULT& result, int64_t now_unix)
{
    if (result.id < OUR_JOB_IDS) return false;   // the reasoner's
    if (job_id == 0 || result.id != job_id) {
        log("remember: dropping a stale job result", true);
        return true;
    }
    job_id = 0;

    const auto say = [this](const std::string& what) { log("remember: " + what); };

    if (!result.reply.ok) {
        log("remember: the model did not answer (" + result.reply.error + ") - nothing changed, trying again later");
        finish_run(now_unix, RETRY_AFTER_FAILURE_SECONDS);
        return true;
    }
    json answer;
    try {
        answer = json::parse(result.reply.content);
    } catch (const std::exception& e) {
        log(std::string("remember: the model's answer was not valid JSON (") + e.what() + ") - nothing changed, trying again later");
        finish_run(now_unix, RETRY_AFTER_FAILURE_SECONDS);
        return true;
    }

    // Read the file afresh: the user may have edited it while the model was thinking.
    std::vector<LINE> lines = read_list();
    drop_expired(lines, job_today);
    ++state.run_counter;   // only a run that really got an answer counts as a sighting
    const APPLY_COUNTS counts = apply_answer(lines, state, answer, job_take.user_text, job_today, now_unix, say);
    save_list(lines);
    state.live_file_id = job_take.new_file_id;
    state.live_offset = job_take.new_offset;
    log("remember: run " + std::to_string(state.run_counter) + " done - added " + std::to_string(counts.added) + ", updated " +
        std::to_string(counts.updated) + ", dropped " + std::to_string(counts.dropped) + ", guesses waiting " +
        std::to_string(state.candidates.size()) + ", rejected " + std::to_string(counts.rejected) + "; the list has " +
        std::to_string(lines.size()) + " line(s)");
    finish_run(now_unix, job_take.more_waiting ? BACKLOG_SECONDS : config.interval_minutes * 60);
    return true;
}

std::string SUBCON_REMEMBER::tool_answer(int64_t now_unix) const
{
    const std::vector<std::string> items = active_items(read_list(), today_string(now_unix));
    json answer = json::object();
    answer["count"] = items.size();
    answer["items"] = items;
    return answer.dump();
}
