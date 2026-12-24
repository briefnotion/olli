#ifndef SIDETRACK_H
#define SIDETRACK_H

#include "ai_root.h"
#include "fled_time.h"

/**
 * SIDETRACK_CLASS (rewrite in progress)
 *
 * No background thread this time - check() is meant to be called once per
 * main-loop tick (main.cpp) and stay non-blocking. See sidetrack.cpp for
 * the actual state machines; this header only declares what that skeleton
 * currently references.
 */
class SIDETRACK_CLASS
{
    private:
        // Dedicated ai_root used for sidetrack's own LLM calls
        // (consolidation, second-guess review, etc.) - fully separate from
        // main_instance so this work never blocks, streams into, or
        // otherwise interferes with the real conversation. Its COMMS
        // (comms is no longer a member of ai_root - see the
        // COMMS-ownership move in ai_root.h) is built locally, on the fly,
        // wherever it's actually needed (create(), and later whatever
        // function actually calls .send()/.process()) - same pattern
        // tools_task_runner.cpp's task-runner automation instance uses - rather than
        // kept as a member here. Unlike that automation instance's own
        // built-ins-only tools_list, though, this one's second-guess review
        // gets the real tools_list and tool_worker (both passed through
        // from main.cpp, not a throwaway/nullptr) - see run_second_guess()'s
        // own comment (sidetrack.cpp) for why.
        // A pointer, not a member object, because which backend it is (ollama,
        // gemini...) is only known once main.cpp has chosen one: create() makes
        // it with main_instance.make_sibling(), so sidetrack always follows the
        // main chat's backend.
        std::unique_ptr<ai_root> SIDETRACK_CHAT_INSTANCE;

        int consolidation_stage = 0;
        int context_clear_stage = 0;
        int second_guess_stage = 0;

        // history.size() as of the last run_second_guess() tick - self-
        // contained rather than sharing check()'s own PREVIOUS_HISTORY_SIZE
        // (per "all code in run_second_guess()"). Its one job: notice a new
        // turn landed while stage sat at 100 (a previous review already
        // finished) so there's a way back to 0 to review the new one too -
        // without this, second_guess_stage had no path off 100 at all once
        // it got there, ever again.
        size_t SECOND_GUESS_PREVIOUS_HISTORY_SIZE = 0;

        // Counts consecutive second-guess cycles chained off its own prior
        // follow-up (each one is itself an "assistant" reply, same as a
        // real one - see the reset check's own comment) rather than off a
        // genuine new user turn. Resets to 0 the moment a real user message
        // shows up. Capped at SECOND_GUESS_MAX_CHAIN so a review that keeps
        // finding more to say about its own last follow-up can't chain
        // forever - deliberately not preventing the chain outright (second-
        // guessing its own second-guess is fine), just bounding it.
        int second_guess_chain_count = 0;
        static constexpr int SECOND_GUESS_MAX_CHAIN = 10;

        // Names of any real tool calls SIDETRACK_CHAT_INSTANCE actually
        // dispatched during the current review pass (stages 3/5,
        // run_second_guess()) - it's handed the real tool_worker/comms, so
        // a call it makes has real side effects (a light actually turning
        // off), same as anything the main chat itself dispatches. Captured
        // right before handle_instance_tools() (poll_second_guess_call())
        // clears last_received.tool_calls to dispatch it - by stage 6, that
        // list is already empty, so this is the only place that moment is
        // still visible. Used so stage 6 can commit a visible note to the
        // real conversation whenever real action was taken, even if the
        // accompanying spoken text was empty - a real-world side effect
        // should never be silent just because there was nothing to say
        // alongside it. Cleared once stage 6 uses it.
        std::vector<std::string> second_guess_actions_taken;

        // How long to wait after a turn finishes before running the
        // second-guess review - short, since this isn't waiting for real
        // idle like consolidation/context-clear, just a brief grace period.
        double SECOND_GUESS_WAIT_TIME = 2.0 * 1000.0; // ms
        TIMED_IS_READY_SIMPLE SECOND_GUESS_WAIT_TIMER;

        // history.size() as of the end of the last check() tick - a
        // real submission, tool result, or anything else that grows
        // history counts as activity too, not just an in-flight
        // interrupt (main_instance.status.interrupt_signal only reflects
        // that, not "did anyone do anything").
        size_t PREVIOUS_HISTORY_SIZE = 0;

        double IDLE_WAIT_TIME_FOR_CONSOLIDATION = 1.0 * 60.0 * 1000.0; // ms
        TIMED_IS_READY_SIMPLE IDLE_WAIT_TIMER_FOR_CONSOLIDATION;

        double IDLE_WAIT_TIME_FOR_CONTEXT_CLEAR = 30.0 * 60.0 * 1000.0; // ms
        TIMED_IS_READY_SIMPLE IDLE_WAIT_TIMER_FOR_CONTEXT_CLEAR;

        // "About the user" paragraph (history slot -2) - see
        // run_about_user(). Has its own chat instance, created the first time
        // it is needed, so it never shares SIDETRACK_CHAT_INSTANCE (and its
        // gating) with second-guess and consolidation. Its own private COMMS
        // too: nothing it says is ever streamed to the screen or spoken.
        int about_user_stage = 0;
        std::unique_ptr<ai_root> ABOUT_USER_CHAT;
        COMMS about_user_comms;
        size_t ABOUT_USER_PREVIOUS_HISTORY_SIZE = 0;
        double IDLE_WAIT_TIME_FOR_ABOUT_USER = 5.0 * 60.0 * 1000.0; // ms
        TIMED_IS_READY_SIMPLE IDLE_WAIT_TIMER_FOR_ABOUT_USER;
        // Repeat: once parked at stage 100, run again after this long (activity restarts it sooner anyway). Only the
        // -2 paragraph and the -3 quick note repeat - a changed notes file or a note that arrived while nothing was
        // typed would otherwise wait for the next interaction. Second-guess, consolidation and the context clear are
        // deliberately one-shot per interaction and do not repeat.
        double ABOUT_USER_REPEAT_INTERVAL = 30.0 * 60.0 * 1000.0; // ms
        TIMED_IS_READY_SIMPLE ABOUT_USER_REPEAT_TIMER;
        bool about_user_repeat_armed = false;

        // Subcon's quick note (history slot -3) - see run_subcon_note(), which lists the stages. No chat instance of its
        // own: it asks subcon's peek_subcon_notes tool (through tool_worker) and builds the message in code.
        int subcon_note_stage = 0;
        size_t SUBCON_NOTE_PREVIOUS_HISTORY_SIZE = 0;
        double SUBCON_NOTE_POLL_INTERVAL = 60.0 * 1000.0; // ms - wait after activity before asking subcon
        double SUBCON_NOTE_CALL_TIMEOUT = 20.0;           // seconds
        TIMED_IS_READY_SIMPLE SUBCON_NOTE_POLL_TIMER;
        double SUBCON_NOTE_REPEAT_INTERVAL = 30.0 * 60.0 * 1000.0; // ms - parked at 100, check again after this long
        TIMED_IS_READY_SIMPLE SUBCON_NOTE_REPEAT_TIMER;
        bool subcon_note_repeat_armed = false;
        std::string subcon_note_call_id;
        std::chrono::steady_clock::time_point subcon_note_call_started;
        unsigned subcon_note_call_counter = 0;
        std::string subcon_note_result;         // subcon's answer, between stage 3 and stage 4
        std::string subcon_note_installed_text; // what -3 says now ("" = unknown or none)
        bool subcon_note_tool_state_known = false; // so the first state seen (offered or not) is logged, then every change
        bool subcon_note_tool_was_offered = false;

        // The remember list (history slot -7) - see run_remember_list(), which lists the stages. Same shape as the -3 quick note:
        // no chat instance of its own, it asks subcon's get_remember_list tool (through tool_worker) and builds the slot in code.
        int remember_stage = 0;
        size_t REMEMBER_PREVIOUS_HISTORY_SIZE = 0;
        double REMEMBER_POLL_INTERVAL = 60.0 * 1000.0; // ms - wait after activity before asking subcon
        double REMEMBER_CALL_TIMEOUT = 20.0;           // seconds
        TIMED_IS_READY_SIMPLE REMEMBER_POLL_TIMER;
        double REMEMBER_REPEAT_INTERVAL = 30.0 * 60.0 * 1000.0; // ms - parked at 100, check again after this long
        TIMED_IS_READY_SIMPLE REMEMBER_REPEAT_TIMER;
        bool remember_repeat_armed = false;
        std::string remember_call_id;
        std::chrono::steady_clock::time_point remember_call_started;
        unsigned remember_call_counter = 0;
        std::string remember_result;         // subcon's answer, between stage 3 and stage 4
        std::string remember_installed_text; // what -7 says now ("" = unknown or none)
        bool remember_tool_state_known = false;
        bool remember_tool_was_offered = false;

        // Memory inserts - history slots -4 (possible goal) and -5 (how the user seems), see run_memory_inserts(), which lists
        // the stages. One routine with a list of sub-jobs (memory_inserts::jobs()) run one after another, each its own model
        // call in MEMORY_CHAT (created the first time it is needed, no tools, never streams, never saved). Own private COMMS.
        // MEMORY_PREVIOUS_COUNT counts only the real conversation (protected slots excluded), so its own inserts - and the
        // other slot routines' - are never mistaken for activity. It does not repeat: the conversation only changes
        // through activity.
        int memory_stage = 0;
        size_t memory_job = 0;
        std::unique_ptr<ai_root> MEMORY_CHAT;
        COMMS memory_comms;
        size_t MEMORY_PREVIOUS_COUNT = 0;
        double IDLE_WAIT_TIME_FOR_MEMORY = 1.0 * 60.0 * 1000.0; // ms
        TIMED_IS_READY_SIMPLE IDLE_WAIT_TIMER_FOR_MEMORY;

        // The recap (slot -6) is written by run_clear_context() just before it erases the conversation. Its model call has
        // its own chat so it can never collide with MEMORY_CHAT's. recap_state: 0 none, 1 call in flight, 2 aborting (activity
        // arrived, wait for the call to end). recap_has_answer: stage 3 finished a call whose answer stage 4 should read.
        std::unique_ptr<ai_root> RECAP_CHAT;
        COMMS recap_comms;
        int recap_state = 0;
        bool recap_has_answer = false;

        // Runs every PERSISTENT_CHECK_INTERVAL regardless of activity -
        // see persistent_time_checks()'s own comment.
        double PERSISTENT_CHECK_INTERVAL = 10.0 * 60.0 * 1000.0; // ms (10 minutes)
        TIMED_IS_READY_SIMPLE PERSISTENT_CHECK_TIMER;
        size_t MAX_CONTEXT_SIZE = 200; // messages - tune as needed

        void run_second_guess(IO_WORKER_CLASS& io_worker, ai_root& main_instance, COMMS& comms, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, CLASS_SYSTEM* system);
        void persistent_time_checks(ai_root& main_instance);
        void run_consolidation(ai_root& main_instance);
        void run_clear_context(ai_root& main_instance);
        void run_about_user(ai_root& main_instance);
        void run_subcon_note(ai_root& main_instance, TOOL_WORKER_CLASS* tool_worker);
        void run_remember_list(ai_root& main_instance, TOOL_WORKER_CLASS* tool_worker);
        void run_memory_inserts(ai_root& main_instance);

    public:
        // main_instance: sidetrack's own instance is made from it with
        // make_sibling() (same backend - ollama, gemini...) and given a copy
        // of its PROPS (model, host, port, etc.) so sidetrack's LLM calls hit
        // the same server/model - see ai_root::open()'s two-argument overload,
        // which this uses and which forces LOAD_SAVE_HISTORY_ON_DISK off
        // (this instance's history is scratch, never the real history.json).
        void create(const ai_root& main_instance);
        void check(IO_WORKER_CLASS& io_worker, ai_root& main_instance, COMMS& comms, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, CLASS_SYSTEM* system);

        // Same crash ai_root::request_exit()/shutdown_background_tasks()
        // guard against, for SIDETRACK_CHAT_INSTANCE - if a second-guess/
        // consolidate pass is still mid-response when the whole program
        // exits, its own chat_thread was left joinable with nothing left to
        // join it, right up until this instance's own destruction. Called
        // from main.cpp's shutdown sequence.
        void shutdown();

        // Test/debug hook - skips IDLE_WAIT_TIMER_FOR_CONSOLIDATION and runs
        // the consolidation pass immediately. The real check()-driven path
        // (main.cpp) never needs this; it always gets to stage 2 eventually
        // via the timer. See test_consolidation.cpp.
        void force_consolidation(ai_root& main_instance);
};

#endif