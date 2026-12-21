// TOOL_TASK_RUNNER - moved out of tools.cpp (2026-12-21), nothing in it changed.

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <thread>

#include "tools_task_runner.h"
#include "ai_root.h"
#include "user_io.h"
#include "io_worker.h"
#include "tool_worker.h"
#include "tools_task_script.h"
#include "helper_olli.h"
#include "health.h"

// ----
// TOOL_TASK_RUNNER's script-driving state machine (SCRIPT_STATE,
// advance_script_state(), and its command_*() functions) lives in
// tools_task_script.h/.cpp now, not here - see that file for the full
// switch this class's handle_tool() (below) drives every tick.

// No per-instance setup needed - part of the common tool interface (see the note in tools.h).
void TOOL_TASK_RUNNER::configure(ai_root& chat) {
    OLLI_DIRECTORY = chat.PROPS.OLLI_DIRECTORY;
    task_manager.load_all_task(OLLI_DIRECTORY / "scripts");
}

bool TOOL_TASK_RUNNER::iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    return std::equal(a.begin(), a.end(), b.begin(),
                        [](unsigned char ca, unsigned char cb) {
                            return std::tolower(ca) == std::tolower(cb);
                        });
}

void TOOL_TASK_RUNNER::register_tool(ai_root&, json& tools)
{
    tool_functions.clear();

    // Reloaded here too (not just in handle_tool()) so the name list built
    // below reflects a newly added/edited/removed .task file on the very
    // next request - not just the next automation attempt.
    task_manager.load_all_task(OLLI_DIRECTORY / "scripts");

    // Baked directly into the schema despite the token cost of resending it
    // on every request regardless of relevance - deliberate tradeoff for
    // now, revisit if the number of saved tasks ever grows large enough for
    // that to matter (see handle_tool()'s error path, which repeats this
    // same list on a miss - useful independently of scale).
    std::string available_names;
    for (const auto& task : task_manager.TASK_LIST)
    {
        if (!available_names.empty()) available_names += "', '";
        available_names += task.TASK_NAME;
    }

    json task_params = {
        {"type", "object"},
        {"properties", {
            {"intent_phrase", {
                {"type", "string"},
                {"description", "The bare name of the task to run, with no leading verb like "
                                "'run' or 'start'. Available: '" + available_names + "'."}
            }}
        }},
        {"required", {"intent_phrase"}}
    };

    tool_functions.push_back("run_automation_task");
    add_tool(tools, "run_automation_task",
        "Call this tool whenever the user asks to run, start, do, or perform a named task, "
        "routine, or process - even if you're not sure the exact phrase matches a saved one. "
        "A non-matching guess is safe: it returns the list of valid task names so you can "
        "immediately retry with the right one.",
        task_params);
}

void TOOL_TASK_RUNNER::handle_tool(IO_WORKER_CLASS& io_worker, ai_root& chat, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const std::string& name, const json& args, const std::string& tc_id)
{
    if (name != "run_automation_task")
    {
        return;
    }

    bool running_directory = false;
    std::filesystem::path working_dir;

    std::string intent_phrase = args["intent_phrase"];

    // Reloaded fresh on every call (not just once in configure()) so an
    // edited/added/removed .task file takes effect on the very next
    // "run automation task" without needing an olli restart.
    task_manager.load_all_task(OLLI_DIRECTORY / "scripts");

    comms.INPUT_FROM_SYSTEM.set("[TaskRunner] Searching for automation matching: \"" + intent_phrase + "\"\n");
    io_worker.exchange(comms, tool_worker);

    auto task_it = std::find_if(
        task_manager.TASK_LIST.begin(),
        task_manager.TASK_LIST.end(),
        [this, &intent_phrase](const TASK_SIMPLE& task) {
            return iequals(task.TASK_NAME, intent_phrase);
        }
    );

    bool task_found = (task_it != task_manager.TASK_LIST.end());

    if (task_found)
    {
        // TASK_LIST is hardcoded in memory for now (tools_helper.cpp) while
        // this is being debugged - the plan is to load task definitions from
        // disk into memory at olli startup once the system grows. This
        // in-memory lookup is a placeholder for that.
        //
        // A copy, not a reference into the list: a [RUN:name] line starts a
        // nested handle_tool() call, which reloads task_manager.TASK_LIST
        // (clearing it) while this script is still reading its commands.
        const TASK_SIMPLE found_task = *task_it;

        // The automation runs on its own background instance so it doesn't
        // block the main chat loop - see ai_root::spawn_background_task().
        // instance_comms is that instance's own real, persistent COMMS -
        // paired with it in chat's own background_tasks, not a throwaway.
        auto [instance, instance_comms] = chat.spawn_background_task();

        // Bright, distinct from the main chat's white/grey (comms.h's own
        // defaults) - pair indices 2/3 duplicated from user_io.cpp's own
        // PAIR_TASK_RUNNER_LLM/PAIR_TASK_RUNNER_USER (private to that file),
        // same "duplicated index, kept simple" tradeoff as comms.h's own
        // defaults make for pair 1. Relies on user_io.cpp's matching
        // init_pair(2, COLOR_CYAN, -1)/init_pair(3, COLOR_YELLOW, -1) calls
        // having actually run (guarded by ncurses_colors_available).
        instance_comms.INPUT_FROM_LLM_COLOR = COLOR_PAIR(2) | A_BOLD;  // bright cyan
        instance_comms.INPUT_FROM_USER_COLOR = COLOR_PAIR(3) | A_BOLD; // bright yellow

        instance.debug_label = "task-runner:" + intent_phrase;
        DEBUG_LOG_CLASS::instance().log_event(instance.debug_label, "instance created");

        // Give the spawned instance the task's own purpose as its opening
        // persona instead of the generic default (ai_root.h) - AI_OPENING
        // is never empty at this point (it always starts at that default),
        // so this always applies for a task-runner automation instance.
        instance.AI_OPENING = found_task.TASK_PURPOSE;

        instance.PROPS.stream_output = true;

        instance.open(tools_list, chat.PROPS);

        // A scratch directory for the task, cleaned up (remove_all below)
        // once the automation finishes.
        if (found_task.TASK_DIRECTORY != "")
        {
            working_dir = OLLI_DIRECTORY / (found_task.TASK_DIRECTORY);
            std::filesystem::create_directories(working_dir);
            running_directory = true;
        }

        // Separate from working_dir above, and separate from working_dir's
        // own lifetime too - a plain local, never remove_all()'d, so
        // whatever FILE_IN/FILE_APPEND (advance_script_state()) leaves here
        // persists indefinitely after this function returns. Always
        // computed, regardless of whether TASK_DIRECTORY is set - falls
        // back to TASK_NAME (also run through sanitize_path_segment()) when
        // it isn't.
        std::filesystem::path files_dir = OLLI_DIRECTORY / "files" /
            sanitize_path_segment(found_task.TASK_DIRECTORY.empty() ? found_task.TASK_NAME : found_task.TASK_DIRECTORY);

        std::string success_log = "SUCCESS: Automation found. Sequence loading...";
        chat.send_tool_result(tc_id, success_log);


        SCRIPT_STATE state = SCRIPT_STATE::GET_COMMAND;
        size_t i = 0;
        std::string current_input;

        // Held here (this function's own stack, nothing new on tool_worker
        // or the instance) instead of letting instance.process() drain them
        // live, when found_task.delay_tool_returns (the default) - a stray
        // remote-tool event/result mid-script (a timer firing, presence
        // changing) used to get absorbed into this throwaway instance and
        // narrated under its own system prompt, out of context, instead of
        // ever reaching the real conversation. Replayed once the script's
        // own command list is done, below.
        std::vector<TOOL_RESULT> held_results;
        std::vector<TOOL_EVENT> held_events;

        // [WAIT_FOR_RESULT] support. wait_baseline_results is how many
        // items were already sitting in held_results before the command
        // this marker is waiting on even started - captured in
        // pre_command_result_baseline at the one tick EXECUTE_COMMAND runs
        // (see below), NOT when the marker itself is later reached. That
        // distinction matters: a fast remote tool (a local clock, say) can
        // answer within a tick or two, well before the script even gets to
        // its own [WAIT_FOR_RESULT] line - capturing "late" would fold that
        // already-arrived answer into the baseline instead of catching it,
        // confirmed live (the wait just hung, waiting for a second answer
        // that was never coming). Anything already queued before the
        // triggering command even started (e.g. an earlier, unmarked
        // command's own result) is a stale backlog item, not what this
        // wait is for - left completely alone, still reported normally in
        // the end-of-script replay below. held_events is deliberately not
        // part of this at all, see the WAIT_TOOL_RESULT handling below for
        // why.
        size_t pre_command_result_baseline = 0;
        size_t wait_baseline_results = 0;
        bool wait_baseline_set = false;

        // How long a single [WAIT_FOR_RESULT] line gets before giving up -
        // deliberately its own, much shorter bound than tool_worker's own
        // general CALL_TIMEOUT_SECONDS (300s, tool_worker.h), which is what
        // this state used to lean on with no bound of its own. This whole
        // while loop runs synchronously on whatever thread dispatched this
        // script (the main thread, for a script the main chat itself
        // kicked off) - nothing else in the program can run until it
        // returns, so a stuck wait doesn't just stall this one script, it
        // freezes the entire program for as long as it waits. Confirmed
        // live (2026-09-23): a call that never got a real answer left the
        // whole chat channel unresponsive - bye included - for the full
        // multi-minute stretch. 30s is generous for any tool that's
        // actually connected and working; a call that hasn't answered by
        // then almost certainly never will this session.
        constexpr int WAIT_FOR_RESULT_TIMEOUT_SECONDS = 30;
        std::chrono::steady_clock::time_point wait_deadline;

        // Save slot for ENABLE_KEYBOARD_INPUT, persistent across whatever
        // multi-tick WAIT_ENTER/WAIT_ASK wait is currently in progress - see
        // command_pause()'s own comment (tools_task_script.h) for what this
        // is for. Initial value never actually read before being set by
        // whichever command first uses it.
        bool keyboard_was_enabled = true;

        // Return line for each [GOSUB] still open - see command_gosub()
        // (tools_task_script.h). Empty whenever the script is not inside a sub.
        std::vector<size_t> call_stack;

        // The variables of a LANGUAGE: 2 script - see SCRIPT_VARIABLES
        // (tools_task_script.h). Empty and unused by the old language.
        SCRIPT_VARIABLES variables;

        // When the current [ASK:seconds...] gives up waiting - see
        // command_ask() (tools_task_script.h). A default-constructed
        // time_point means the wait in progress has no time limit.
        std::chrono::steady_clock::time_point ask_deadline;

        // How many tasks may be running inside one another through [RUN:name]
        // (this one included) before the script is stopped - so a task that
        // runs itself ends with an error instead of never ending.
        constexpr int MAX_RUN_DEPTH = 4;

        // One flat loop drives the whole script - same shape as the main
        // chat's own while loop (main.cpp), just with the state machine
        // below standing in for "type a line". instance.process() and
        // io_worker.exchange() each run exactly once per tick no matter
        // what state we're in, so the instance's own tools/timers keep
        // ticking and the screen stays live even while paused on
        // [PAUSE]/[ASK] - instead of three separate nested
        // while-loops each spinning their own exchange() calls.
        while (state != SCRIPT_STATE::DONE)
        {
            // EXECUTE_COMMAND is transient - one tick only, always moving
            // straight to WAIT_RESPONSE before the loop comes back around
            // (command_execute_command(), tools_task_script.cpp) - so
            // catching state here, before this same tick's own pre-drain
            // below runs, is exactly "held_results.size() the instant
            // before this command's own request goes out". See
            // pre_command_result_baseline's own comment above for why this
            // has to happen here and not when [WAIT_FOR_RESULT] is reached.
            if (state == SCRIPT_STATE::EXECUTE_COMMAND)
            {
                pre_command_result_baseline = held_results.size();
            }

            // Taken out from under instance.process()'s own PART 5 (ai_root.cpp)
            // before it runs, so there's nothing left for it to drain/narrate
            // live this tick - held_results/held_events above just accumulate
            // whatever shows up, tool_worker's own buffering unaffected
            // either way. instance.process() itself is called completely
            // unchanged right after (see its own comment below) - this
            // doesn't touch its signature or behavior at all, so the loop
            // keeps whatever incidental pacing it already had from that call.
            if (found_task.delay_tool_returns && tool_worker)
            {
                // Only claims results for calls this instance itself
                // dispatched (instance.outstanding_tool_call_ids, ai_root.h) -
                // the old blind get_pending_result(out) drained whatever
                // was oldest in tool_worker's shared queue regardless of
                // which instance it actually belonged to, which could (and
                // did) steal a different instance's own result out from
                // under it. held_events is left as a blind drain for now -
                // events have no call_id to match against at all yet (see
                // TODO.md's event/result correlation entry).
                TOOL_RESULT held_result;
                for (auto it = instance.outstanding_tool_call_ids.begin(); it != instance.outstanding_tool_call_ids.end(); )
                {
                    if (tool_worker->get_pending_result(*it, held_result))
                    {
                        held_results.push_back(held_result);
                        it = instance.outstanding_tool_call_ids.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }

                TOOL_EVENT held_event;
                while (tool_worker->get_pending_event(held_event))
                    held_events.push_back(held_event);
            }

            // nullptr, not the real CLASS_SYSTEM: this automation instance
            // is isolated from the real system's, same reasoning as
            // sidetrack.cpp's own nullptr call site (see TOOL_BASE::check()'s
            // comment in tools.h). tools_list/tool_worker are both real,
            // though - shares the caller's own, same reasoning as
            // TOOL_DELEGATOR's own handle_tool(): the script can actually go
            // do something under its own judgment, not just talk about it.
            instance.process(io_worker, nullptr, tools_list, tool_worker, instance_comms);

            // [WAIT_FOR_RESULT] - advance_script_state()'s own case for this
            // state is a no-op (tools_task_script.cpp); resolving it needs
            // held_results, which only this loop has. Waits specifically for
            // a result arriving after the triggering command started
            // (wait_baseline_results, copied from pre_command_result_
            // baseline above - not re-captured here, see its own comment for
            // why), not just whatever's at the front - an earlier, unmarked
            // command's own stale result sitting ahead of it in the queue is
            // left untouched, still reported normally in the end-of-script
            // replay below, not mistaken for the answer this particular
            // wait is for. held_events is deliberately never
            // checked here at all - an event is by definition unsolicited
            // (a timer firing on its own, presence changing), never a direct
            // response to anything this script just asked, so one landing
            // during the wait (confirmed live: a timer set earlier in the
            // same script expiring mid-wait) must not be mistaken for the
            // answer either - it just joins the normal backlog like any
            // other event would. Narrates the real result immediately,
            // in-context, instead of holding it that long. Nothing new yet
            // just means staying in this state and checking again next tick;
            // tool_worker's own CALL_TIMEOUT_SECONDS (tool_worker.h) already
            // bounds how long that can go on for, so this can't hang forever
            // on a broken remote tool.
            if (state == SCRIPT_STATE::WAIT_TOOL_RESULT)
            {
                if (!wait_baseline_set)
                {
                    wait_baseline_results = pre_command_result_baseline;
                    wait_baseline_set = true;
                    wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_FOR_RESULT_TIMEOUT_SECONDS);
                }

                if (held_results.size() > wait_baseline_results)
                {
                    TOOL_RESULT result = held_results[wait_baseline_results];
                    held_results.erase(held_results.begin() + static_cast<std::ptrdiff_t>(wait_baseline_results));
                    instance.send_tool_result(result.call_id, result.response);
                    instance.integrate_tool_result(tool_worker, instance_comms, result.special_instruction, result.response);
                    ++i;
                    state = SCRIPT_STATE::GET_COMMAND;
                    wait_baseline_set = false;
                }
                else if (std::chrono::steady_clock::now() >= wait_deadline)
                {
                    // Gave up - see WAIT_FOR_RESULT_TIMEOUT_SECONDS's own
                    // comment above for why this can't just keep waiting
                    // indefinitely. A synthetic call_id (no real call ever
                    // answered) - same "descriptive, not a real id" pattern
                    // pending_tool_calls' own action follow-ups already use
                    // (ai_root.cpp's "system_action_" + timestamp) - narrated
                    // the same honest way a real timeout error already is,
                    // so the script's own next line (and whoever's reading
                    // the transcript) knows this one didn't come back, not
                    // that it silently succeeded.
                    std::string timeout_message = "Error: no response within " +
                        std::to_string(WAIT_FOR_RESULT_TIMEOUT_SECONDS) + " seconds.";
                    instance.send_tool_result("wait_for_result_timeout", timeout_message);
                    instance.integrate_tool_result(tool_worker, instance_comms, "", timeout_message);
                    ++i;
                    state = SCRIPT_STATE::GET_COMMAND;
                    wait_baseline_set = false;
                }
            }
            else if (state == SCRIPT_STATE::RUN_TASK)
            {
                // [RUN:name] - "[RUN:" is 5 chars; the trailing "]" is 1 more.
                // [RUN:name] in the old language; run("name") in LANGUAGE: 2 leaves
                // the name in the variables (command_get_line()).
                const std::string& run_line = found_task.COMMANDS[i];
                std::string run_name = (found_task.language == 2) ? variables.run_name : run_line.substr(5, run_line.size() - 5 - 1);

                bool run_known = std::any_of(
                    task_manager.TASK_LIST.begin(),
                    task_manager.TASK_LIST.end(),
                    [this, &run_name](const TASK_SIMPLE& task) { return iequals(task.TASK_NAME, run_name); });

                if (!run_known)
                {
                    instance_comms.INPUT_FROM_LLM.set("--------------------------\nSCRIPT ERROR: there is no task named '" + run_name + "' for " + run_line + "\n");
                    state = SCRIPT_STATE::DONE;
                }
                else if (run_depth + 1 >= MAX_RUN_DEPTH)
                {
                    instance_comms.INPUT_FROM_LLM.set("--------------------------\nSCRIPT ERROR: more than " + std::to_string(MAX_RUN_DEPTH) + " tasks running inside one another (a task running itself forever?): " + run_line + "\n");
                    state = SCRIPT_STATE::DONE;
                }
                else
                {
                    instance_comms.INPUT_FROM_LLM.set("--------------------------\nRUNNING: " + run_name + "\n");
                    io_worker.exchange(instance_comms, tool_worker);

                    // Through the same entry point the model uses, so the
                    // inner task gets its own instance and its own report,
                    // which lands in this script's history like any tool
                    // result. The tool call id is made up - there is no
                    // real call behind this one.
                    ++run_depth;
                    handle_tool(io_worker, instance, tools_list, tool_worker, instance_comms, "run_automation_task", json{{"intent_phrase", run_name}}, "run_task_" + std::to_string(run_depth));
                    --run_depth;

                    ++i;
                    state = SCRIPT_STATE::GET_COMMAND;
                }
            }
            else
            {
                advance_script_state(state, i, current_input, found_task, instance, instance_comms, tool_worker, files_dir, keyboard_was_enabled, call_stack, ask_deadline, variables);
            }

            io_worker.exchange(instance_comms, tool_worker);

            // Ctrl+C during a running task - exchange() just above relays
            // it onto instance_comms (this loop passes its own instance_
            // comms, not the main chat's), where nothing else reads it:
            // main.cpp's own EXIT_REQUESTED check never gets a turn while
            // this loop has the main thread blocked. Treat it as "the
            // command list just ended" rather than plumbing a real olli
            // shutdown through here - lets a big/runaway automation be
            // stopped without killing the whole program.
            if (instance_comms.EXIT_REQUESTED)
            {
                instance_comms.EXIT_REQUESTED = false;
                state = SCRIPT_STATE::DONE;
            }

            // This loop has no pacing of its own otherwise - every call in
            // it (instance.process(), advance_script_state(), exchange())
            // can in principle return almost immediately, so without this
            // it can spin as fast as the CPU allows instead of ticking at a
            // sane rate. Same ~20ms cadence as tool_worker's own thread_main()
            // (tool_worker.cpp) and IO_WORKER_CLASS's main loop (main.cpp).
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        // Safety net - WAIT_RESPONSE already joins instance.chat_thread once
        // is_processing clears, so this is normally a no-op by the time we
        // get here; just making sure nothing joinable is left dangling.
        if (instance.chat_thread.joinable())
        {
            instance.chat_thread.join();
        }

        // Replay whatever got held above, on instance/instance_comms - same
        // treatment instance.process()'s own PART 5 (ai_root.cpp) would have
        // given each one live, just deferred to here so it happens in the
        // script's own voice/context instead of interleaved with whatever
        // command was running when it actually arrived. send()/
        // integrate_tool_result() block until the model's reply is fully
        // generated (no internal threading), so each of these completes
        // before the next starts - no separate wait loop needed for them.
        for (auto& result : held_results)
        {
            instance.send_tool_result(result.call_id, result.response);
            instance.integrate_tool_result(tool_worker, instance_comms, result.special_instruction, result.response);
        }

        for (auto& event : held_events)
        {
            if (!event.message.empty())
            {
                // Same is_own framing distinction instance.process()'s own
                // PART 5 (ai_root.cpp) would apply - DELIBERATELY not acted on
                // right now, for the same reason: it reliably provoked a
                // follow-up tool call that then collided with a live,
                // reproduced full-program hang. See ai_root.cpp's PART 5
                // comment (same event-narration code, just here for the
                // task-runner's own end-of-script replay) for the full
                // writeup - not repeated here.
                std::string framing = "";

                instance.integrate_tool_result(tool_worker, instance_comms, framing, event.message);
            }

            // NOT instance.pending_tool_calls - instance is a background_
            // tasks entry (chat.spawn_background_task()) that gets erased
            // once this function marks it complete below, and process()'s
            // own PART 2 (ai_root.cpp) explicitly passes nullptr for tool_worker
            // on every tick after that (by design - a background task is
            // assumed fully drained by the time handle_tool() returns), so
            // anything still sitting in instance's own queue by then could
            // never actually reach a real remote tool. chat.pending_tool_
            // calls is the real, long-lived conversation's own queue - its
            // regular ticking (main.cpp) picks this up and dispatches it
            // for real, whenever tool_worker's response actually arrives,
            // same as any other out-of-band event already does today.
            if (!event.action_tool.empty())
            {
                chat.tool_calls_this_turn = 0;
                chat.pending_tool_calls.push({
                    "system_action_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()),
                    event.action_tool,
                    event.action_arguments
                });
            }
        }

        // WAIT_RESPONSE resets this to false right after each command
        // (including the last one) so it can tell a finished command from
        // a still-in-flight one - see its own comment. Setting it back to
        // true here, once the whole script is done, is what lets
        // ai_root::process()'s PART 2 (ai_root.cpp) recognize this
        // instance as finished and erase it from chat.background_tasks;
        // without this it would never be freed.
        //
        // last_received.response still holds the final command's reply -
        // cleared here too, otherwise PART 2's own "if the task produced a
        // response, relay it" check (ai_root.cpp) would fire a second,
        // redundant narration of the same completion chat.integrate_tool_
        // result() below already reports.
        instance.last_received.complete = true;
        instance.last_received.response.clear();

        {
            success_log = "SUCCESS: Automation Complete";
            chat.send_tool_result(tc_id, success_log);
            chat.integrate_tool_result(tool_worker, comms, "", instance.gather_history());
        }

        DEBUG_LOG_CLASS::instance().log_event(instance.debug_label, "instance closed");

        if (running_directory)
        {
            std::filesystem::remove_all(working_dir);
        }
    }
    else
    {
        // Also listed in register_tool()'s intent_phrase description, but
        // repeated here on the miss itself too - a bad guess gets the valid
        // list put right back in front of the model at the exact point it
        // needs it, instead of relying on it having been read carefully
        // further back in the same request's tool schema.
        std::string available;
        for (const auto& task : task_manager.TASK_LIST)
        {
            if (!available.empty()) available += "', '";
            available += task.TASK_NAME;
        }

        std::string error_msg = "ERROR: No automation found for '" + intent_phrase + "'. "
                                 "Available automations: '" + available + "'.";

        chat.send_tool_result(tc_id, error_msg);
        chat.integrate_tool_result(tool_worker, comms, "", error_msg);
    }
}

bool TOOL_TASK_RUNNER::check(IO_WORKER_CLASS& io_worker, ai_root& chat, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const ToolCall& tc) {
    if (tc.name != "run_automation_task")
        return false;

    chat.log("[System] Tool call received: " + tc.name + "\n");

    handle_tool(io_worker, chat, tools_list, tool_worker, comms, tc.name, tc.arguments, tc.id);

    return true;
}

// No periodic work needed - part of the common tool interface (see the note in tools.h).
void TOOL_TASK_RUNNER::monitor_tool(ai_root&, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS*, COMMS&) {}
