// SUBCON_REMEMBER - the part of subcon that keeps remember_list.txt up to date (2026-12-24). The rules (file format, expiry,
// the quote check, the two-sightings rule) are in remember_list.* and tested there; this class only gathers the inputs, asks
// the model, and writes the result.
//
// One run, every remember_interval_minutes (default 180; the first one two minutes after the profile is known):
//   1. read the list file (the user may have edited it)
//   2. layer 1, no model: each saved reminder in collection/Olli_Remembers not seen before becomes a line
//   3. drop dated lines whose day has passed
//   4. layer 2: take what the user typed in chat_log.txt since the last run. If there is any, ONE model call with the
//      list and those words; code checks every quote and applies the answer (remember::apply_answer)
//   5. write the list back (only when it changed) and save remember_state.json
//
// The model call goes through the same JOB_WORKER as the think cycle, so a run only starts while the reasoner is idle and
// the worker is free - the reasoner itself already waits for a busy worker. Runs entirely on the main thread; the only other
// thread (the worker) sees a copy of the job.
//
// What is read: <profile>/chat_log.txt (and, once, the archived copy of the previous session in <profile>/chat_logs/ so no
// words are lost at an olli restart), and <profile>/collection/Olli_Remembers/*.txt. Nothing else - not Notes, not the web.
// What is written: <profile>/subcon/remember_list.txt and remember_state.json, nothing else.
//
// A failed model call changes nothing (no cursor moves, no sighting counted); the same words are tried again next run.

#pragma once

#include "job_worker.hpp"
#include "remember_list.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

struct REMEMBER_CONFIG {
    OLLAMA_SETTINGS ollama;             // the model subcon already uses (thinking is switched off for this job)
    bool enabled = true;
    int interval_minutes = 180;
    std::string user_label;             // how the chat log names the user ("Ron"); "" = work it out from the profile folder
};

class SUBCON_REMEMBER {
    public:
        using LOG_FN = std::function<void(const std::string& line, bool file_only)>;

        SUBCON_REMEMBER(JOB_WORKER& worker, LOG_FN log) : worker(worker), log_fn(std::move(log)) {}

        void set_config(REMEMBER_CONFIG new_config) { config = std::move(new_config); }

        // The profile became known (or changed). state_dir is <profile>/subcon. Abandons nothing in flight by itself: a
        // result for an older job is recognised by id and ignored.
        void load(const std::filesystem::path& profile_dir, const std::filesystem::path& state_dir, int64_t now_unix);
        bool loaded() const { return is_loaded; }

        // Cheap when nothing is due. reasoner_idle: the think cycle is not in the middle of a cycle.
        void tick(int64_t now_unix, bool reasoner_idle);

        // A finished JOB_WORKER job. True if it was ours (the caller must not hand it on to the reasoner).
        bool on_job_result(JOB_RESULT& result, int64_t now_unix);

        // What a get_remember_list call answers with: {"count": N, "items": ["reminder, until 2026-12-30: Dentist", ...]}.
        // Read fresh from the file on every call, so a hand edit shows at once. Instant: no model, no worker.
        std::string tool_answer(int64_t now_unix) const;

        bool busy() const { return job_id != 0; }
        std::filesystem::path list_path() const { return list_file; }

    private:
        void log(const std::string& line, bool file_only = false) { log_fn(line, file_only); }
        void run(int64_t now_unix);
        void finish_run(int64_t now_unix, int next_in_seconds);
        void save_state();
        void save_list(const std::vector<remember::LINE>& lines);
        std::vector<remember::LINE> read_list() const;

        // Layer 1.
        bool add_saved_reminders(std::vector<remember::LINE>& lines, const std::string& today);
        // Layer 2: what the user typed since the last run, and where the cursor goes if the run succeeds.
        struct CHAT_TAKE {
            std::string user_text;
            std::string new_file_id;
            uint64_t new_offset = 0;
            bool more_waiting = false;   // the window was full: there is more to read
        };
        CHAT_TAKE take_chat_text();

        JOB_WORKER& worker;
        LOG_FN log_fn;
        REMEMBER_CONFIG config;

        bool is_loaded = false;
        std::filesystem::path profile;
        std::filesystem::path list_file, state_file;
        std::string label;
        remember::STATE state;
        int64_t next_run_at = 0;

        // The run waiting for its model answer.
        uint64_t job_id = 0;
        uint64_t next_job_id = (1ULL << 60);   // far from the reasoner's own ids, which count up from 1
        CHAT_TAKE job_take;
        std::string job_today;
};
