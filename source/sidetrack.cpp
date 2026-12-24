#ifndef SIDETRACK_CPP
#define SIDETRACK_CPP

#include "sidetrack.h"
#include "health.h"
#include "subcon_note.h"
#include "remember_list.h"
#include "memory_inserts.h"
#include "tool_worker.h" // TOOL_WORKER_CLASS::get_pending_result()
#include <algorithm>
#include <fstream>

// Small helper for building the "(Took action on review: ...)" fallback
// note run_second_guess() commits whenever a real tool call happened with
// no accompanying spoken text to fold it into - three separate exit points
// need the identical join, not worth its own header.
static std::string join_strings(const std::vector<std::string>& items, const std::string& separator)
{
    std::string joined;
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i > 0) joined += separator;
        joined += items[i];
    }
    return joined;
}

// Commits a plain "(Took action on review: ...)" note to the real
// conversation - the two early-exit branches in run_second_guess()'s stage
// 4 need this (the DONE-check call itself can still have dispatched a real
// tool call while forming its answer), same rule stage 6 applies to its
// own, richer commit path.
static void commit_action_only_note(ai_root& main_instance, const std::vector<std::string>& actions)
{
    if (actions.empty()) return;

    Message action_note;
    action_note.role = "assistant";
    action_note.content = "(Took action on review: " + join_strings(actions, ", ") + ".)";
    action_note.consolidation_level = 0;
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        main_instance.history.push_back(action_note);
    }
    main_instance.save_history();
}

// Starts SIDETRACK_CHAT_INSTANCE generating a reply to whatever's currently
// sitting in comms.INPUT_FROM_USER, using its own chat_thread - same
// mechanism ai_root::input() uses for the main chat (ai_root.cpp) - so
// run_second_guess() can poll for completion instead of blocking. Only
// entered from a stage that already set INPUT_FROM_USER. comms here is the
// real main chat's own COMMS (passed through from check()), not a separate
// one - see run_second_guess()'s own comment for the tradeoff that implies.
// response_format forwards straight to ai_root::send() - default-
// empty (plain text) for the stage 4 "go ahead" call, set for the stage 2
// DONE-check call (see SECOND_GUESS_RESULT_FORMAT below).
static void start_second_guess_call(ai_root& instance, COMMS& comms,
                                     TOOL_WORKER_CLASS* tool_worker,
                                     const json& response_format = json())
{
    instance.status.interrupt_signal = false;
    instance.is_processing = true;
    if (instance.chat_thread.joinable()) instance.chat_thread.join();
    instance.chat_thread = std::thread([&instance, tool_worker, &comms, response_format]()
    {
        instance.send(tool_worker, comms, "user", response_format);
        instance.is_processing = false;
    });
}

// Structured-output schema for the stage 2 DONE-check call - forces the
// reply into this exact shape via Ollama's own constrained decoding
// (send()'s own comment, ai_root.h) instead of asking for a magic word and
// hoping it lands somewhere findable in free text. Replaces the old
// leading/trailing "DONE" text-matching, which real model replies (an
// explanation, then the marker at the END, not the start) kept missing -
// found live 2026-09-24, a real review self-chained all the way to
// SECOND_GUESS_MAX_CHAIN without a single one of its "DONE" answers ever
// being recognized as such.
static const json SECOND_GUESS_RESULT_FORMAT = {
    {"type", "object"},
    {"properties", {
        {"needs_correction", {{"type", "boolean"}}}
    }},
    {"required", json::array({"needs_correction"})}
};

// Collects the results of any remote tool calls instance has dispatched.
// handle_instance_tools() only queues a remote call (outstanding_tool_call_ids
// plus tool_worker->put_pending_call()); the answer comes back through
// get_pending_result(), which ai_root::process() drains in its PART 5
// (ai_root.cpp). Nothing runs process() on SIDETRACK_CHAT_INSTANCE, so without
// this a remote call's result was never collected - it never reached the
// instance's history or the debug log, and sat in tool_worker's queue for good.
//
// Records the result only (send_tool_result), unlike PART 5, which also has
// the model narrate it via integrate_tool_result(). That narration is a
// synchronous send() that would block the main thread and overwrite
// last_received - the DONE-check's structured reply, or the answer stage 6
// commits - so it is left out on purpose.
static void collect_second_guess_results(ai_root& instance, TOOL_WORKER_CLASS* tool_worker)
{
    if (!tool_worker) return;

    TOOL_RESULT result;
    for (auto it = instance.outstanding_tool_call_ids.begin(); it != instance.outstanding_tool_call_ids.end(); )
    {
        if (tool_worker->get_pending_result(*it, result))
        {
            instance.send_tool_result(result.call_id, result.response);
            it = instance.outstanding_tool_call_ids.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

// Dispatches any tool calls the last call produced - same shape
// ai_root::process()'s own background_tasks handling uses for
// exactly this kind of tick-spanning secondary instance (ai_root.cpp, PART 2)
// - joins the thread once it's done, and reports whether this round is
// truly finished: not just "the network call returned," but also "no tool
// call is still waiting to be dispatched, and every remote one dispatched
// has had its result collected."
static bool poll_second_guess_call(IO_WORKER_CLASS& io_worker, ai_root& instance, COMMS& comms,
                                    std::vector<std::unique_ptr<TOOL_BASE>>& tools_list,
                                    TOOL_WORKER_CLASS* tool_worker,
                                    CLASS_SYSTEM* system)
{
    // comms is the real main chat's own. ai_root::input() (ai_root.cpp)
    // only clears INTERRUPTED when it's the one consuming it - gated on its
    // own is_processing, which is false the whole time second-guess is
    // running (it only starts once the main turn has already finished). So
    // a bare interrupt (no ENTER_PRESSED - e.g. a spoken interrupt phrase or
    // a keystroke) fired during this window never reaches that clear and
    // would dangle true otherwise. Safe to clear it here: main.cpp's loop
    // always runs chat.input() before sidetrack.check() each tick, so by
    // the time we see it as true, main already had its chance to consume it
    // this same tick - and every later is_processing transition on main's
    // side comes bundled with its own fresh ENTER_PRESSED clear regardless.
    if (comms.INTERRUPTED)
    {
        instance.stop();
        comms.INTERRUPTED = false;
        DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "interrupted mid-response - stopping");
    }

    instance.handle_instance_tools(io_worker, system, tools_list, tool_worker, comms);
    collect_second_guess_results(instance, tool_worker);

    if (!instance.is_processing && instance.chat_thread.joinable())
    {
        instance.chat_thread.join();
    }

    // last_received.complete deliberately not checked here - an interrupted
    // call is still "over" (is_processing false, thread joined), it just
    // finished uncleanly. Stage 4/6 (run_second_guess) already handle a
    // !complete result explicitly; gating advancement on complete here
    // stalled stage 3/5 forever on any interrupt, since a call that ends
    // interrupted never becomes complete after the fact.
    //
    // outstanding_tool_call_ids must be empty too, so a remote action has
    // actually finished before the next review looks at its effects. A call
    // that never answers can't stall this forever: tool_worker hands back a
    // timeout error as its result (CALL_TIMEOUT_SECONDS, tool_worker.h).
    return !instance.is_processing &&
           instance.last_received.tool_calls.empty() &&
           instance.outstanding_tool_call_ids.empty();
}

// Makes (the first time) and sets up one of sidetrack's private chats for a single JSON-answer call with no tools - the
// memory inserts' and the recap's. It never streams or saves, and follows whatever backend and model the main chat has
// now (it is made once, so a model switch has to be copied here each time). Its history is emptied and given just the
// instructions, as a protected system message. The caller sets the user turn and starts the call.
static void prepare_json_chat(std::unique_ptr<ai_root>& chat, ai_root& main_instance, const std::string& label, const std::string& instructions)
{
    if (!chat)
    {
        chat = main_instance.make_sibling();
        std::vector<std::unique_ptr<TOOL_BASE>> no_tools;
        chat->open(no_tools, main_instance.PROPS);
    }
    chat->debug_label = label;
    chat->PROPS.backend = main_instance.PROPS.backend;
    chat->PROPS.model = main_instance.PROPS.model;
    chat->PROPS.use_thinking = false;
    chat->PROPS.stream_output = false;
    chat->PROPS.stream_thinking = false;

    chat->clear_history();
    Message system_message;
    system_message.role = "system";
    system_message.content = instructions;
    system_message.consolidation_level = -1;
    chat->history.push_back(system_message);
}

void SIDETRACK_CLASS::run_second_guess(IO_WORKER_CLASS& io_worker, ai_root& main_instance, COMMS& comms, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, CLASS_SYSTEM* system)
{
    // A finished review (stage 100) otherwise has no way back to 0 - a new
    // ASSISTANT REPLY completing is what should make that happen, same idea
    // as check()'s own shared history-size reset for consolidation/context-
    // clear, just self-contained here instead of shared with those. Not
    // just "history grew": send() (ai_root.cpp) pushes the user's own
    // submitted message onto history immediately, well before the
    // assistant's reply is pushed once it actually finishes streaming - a
    // bare size check fired on that first growth, triggering second-guess
    // the instant the user hit enter instead of after olli actually
    // responded. Checking the newest message's role filters that out.
    //
    // A real reply and second-guess's own committed follow-up (stage 6) are
    // both "assistant"-role messages, indistinguishable by role alone - so
    // this can restart itself, chaining off its own last answer. Allowed on
    // purpose (second-guessing its own second-guess is fine), but capped by
    // second_guess_chain_count so it can't chain forever. Any genuine new
    // "user" message resets the chain - that's the only thing that proves a
    // human, not the review itself, is what's driving the conversation now.
    if (main_instance.history.size() != SECOND_GUESS_PREVIOUS_HISTORY_SIZE)
    {
        std::string newest_role;
        bool newest_has_tool_calls = false;
        bool newest_is_director_note = false;
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            if (!main_instance.history.empty())
            {
                newest_role = main_instance.history.back().role;
                newest_has_tool_calls = !main_instance.history.back().tool_calls.empty();
                newest_is_director_note = is_director_note(main_instance.history.back());
            }
        }

        // A director's note is labeled "user" too, but it isn't a new turn
        // from the user - it must not reset the chain counter.
        if (newest_role == "user" && !newest_is_director_note)
        {
            second_guess_chain_count = 0;
        }
        // A tool-call-only assistant turn isn't the reply yet - the tool
        // result and the real answer are still coming. Reviewing it started a
        // review that held the one Ollama slot while the chat itself needed it
        // for that answer (seen 2026-11-08 23:19: a ~10 s Hue call, review
        // started 2 s after the tool-call turn, real reply 57 s after the
        // request). The history grows again when the result and then the
        // reply land, and the reply is what starts the review.
        else if (newest_role == "assistant" && !newest_has_tool_calls && second_guess_stage == 100)
        {
            if (second_guess_chain_count < SECOND_GUESS_MAX_CHAIN)
            {
                ++second_guess_chain_count;
                second_guess_stage = 0; // a real reply just landed - ready to review it
            }
            else
            {
                olli_health::note(olli_health::ERROR_KIND::SECOND_GUESS_CAP);
                DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess",
                    "chain limit (" + std::to_string(SECOND_GUESS_MAX_CHAIN) + ") reached - parked until a real user turn");
            }
        }
    }
    SECOND_GUESS_PREVIOUS_HISTORY_SIZE = main_instance.history.size();

    // comms.INTERRUPTED means "abort in-flight generation/speech" (comms.h).
    // Cleared here once consumed, same reasoning as poll_second_guess_call()'s
    // own comment above: ai_root::input() (ai_root.cpp) only clears it
    // when gated on main's own is_processing, which is false throughout this
    // whole pre-start window, so a bare interrupt (no ENTER_PRESSED) would
    // otherwise dangle true indefinitely. This is the same comms the real
    // chat uses for its own submissions - reused rather than an isolated
    // one, on the accepted risk that second-guess's own send() calls
    // (which read/write comms.INPUT_FROM_USER too) could in principle
    // collide with a real user submission landing in the same window.
    if (second_guess_stage < 2 && comms.INTERRUPTED)
    {
        if (second_guess_stage != 0)
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "aborted before starting - main chat interrupted");
        }
        second_guess_stage = 0; // abort - main chat got interrupted before we even started
        comms.INTERRUPTED = false;
        return;
    }

    if (second_guess_stage == 0)
    {
        SECOND_GUESS_WAIT_TIMER.set(SECOND_GUESS_WAIT_TIME);
        second_guess_stage = 1;
    }
    else if (second_guess_stage == 1)
    {
        if (SECOND_GUESS_WAIT_TIMER.is_ready())
        {
            second_guess_stage = 2; // ready to start the review
        }
    }
    else if (second_guess_stage == 2)
    {
        // Dumbest-form throwaway instance, same reasoning as consolidation's
        // (run_consolidation()'s own comment) - except thinking mode is on
        // here, and it gets the real tool_worker (passed in, not nullptr
        // like other sub-agent instances) so it's actually capable of doing
        // something about what it decides needs doing, not just talking
        // about it.
        SIDETRACK_CHAT_INSTANCE->PROPS.model = main_instance.PROPS.model;
        SIDETRACK_CHAT_INSTANCE->PROPS.backend = main_instance.PROPS.backend;
        SIDETRACK_CHAT_INSTANCE->PROPS.host = main_instance.PROPS.host;
        SIDETRACK_CHAT_INSTANCE->PROPS.port = main_instance.PROPS.port;
        SIDETRACK_CHAT_INSTANCE->PROPS.use_thinking = true;
        SIDETRACK_CHAT_INSTANCE->PROPS.LOAD_SAVE_HISTORY_ON_DISK = false;

        // stream_output/stream_thinking are independent gates on
        // comms.INPUT_FROM_LLM/THINKING (ai_root.h/ai_root.cpp) - Ollama's
        // streaming API still runs either way, so thinking still shows up
        // live here, but this call's own plain-text "DONE" answer never
        // reaches comms.INPUT_FROM_LLM at all, so there's nothing to
        // suppress afterward (by the time the call completes, anything
        // that WAS written to comms has already reached the screen live -
        // see the standalone discussion on this). last_received.response
        // still gets the full answer regardless, for the DONE check below.
        SIDETRACK_CHAT_INSTANCE->PROPS.stream_output = false;
        SIDETRACK_CHAT_INSTANCE->PROPS.stream_thinking = true;

        // Distinguishes this instance's own send()-logged messages
        // (DEBUG_LOG_CLASS::log_message(), called unconditionally inside send(),
        // ai_root.cpp) from consolidation's use of the same
        // SIDETRACK_CHAT_INSTANCE in debug_full_history.txt - both used to
        // log under one generic "sidetrack" label, impossible to tell apart.
        SIDETRACK_CHAT_INSTANCE->debug_label = "sidetrack-second-guess";
        DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "review started");

        SIDETRACK_CHAT_INSTANCE->clear_history();
        Message task_note;
        task_note.role = "system";
        task_note.content = "You are reviewing your own last response to the user, given fast without "
                             "much thought so it wouldn't be slow to reply. Check it for two things "
                             "only: was it factually accurate, and did you actually follow through on "
                             "anything you claimed to do (a tool call you said you made but didn't)? "
                             "If either is wrong, correct it. Do not introduce any new action the user "
                             "didn't ask for, and never override or second-guess a decision the user "
                             "has already explicitly made - their own most recent instruction always "
                             "wins, even if you think a different one would have been better.";
        task_note.consolidation_level = -1;
        SIDETRACK_CHAT_INSTANCE->history.push_back(task_note);

        // task_note above only describes what to do, not what's actually
        // being reviewed - without the real exchange, this call was judging
        // completeness of a response it had never seen, which produced
        // fabricated "follow-up" tool calls with no basis in the real
        // conversation (e.g. checking a timer label that was never
        // mentioned). Copy the real last turn in: walk back from the end of
        // main_instance.history to (and including) the last "user" message,
        // so the review gets the actual question, any tool activity in
        // between, and the actual reply - same idea as run_consolidation()'s
        // own working_history copy below, just scoped to one turn instead
        // of the whole conversation.
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            // From the newest real user message, that message included: a director's
            // note labeled "user" doesn't count. (Until 2026-12-23 this started one
            // past it, so the review saw the tool calls and the reply but never the
            // request they answered - it could not tell whether they were warranted.)
            size_t last_user = last_real_user_message(main_instance.history);
            size_t start = (last_user == std::string::npos) ? 0 : last_user;
            for (size_t i = start; i < main_instance.history.size(); ++i) {
                SIDETRACK_CHAT_INSTANCE->history.push_back(main_instance.history[i]);
            }
        }

        comms.INPUT_FROM_USER.set("Was your last reply accurate, and did you really do anything you said "
                                 "you did? Set needs_correction to true only if something was wrong or "
                                 "left unfinished; false if it was fine as-is.");
        start_second_guess_call(*SIDETRACK_CHAT_INSTANCE, comms, tool_worker, SECOND_GUESS_RESULT_FORMAT);

        second_guess_stage = 3;
    }
    else if (second_guess_stage == 3)
    {
        // Waiting on the first ("is there more?") call - including
        // dispatching/narrating any tool call it decides to make (e.g.
        // actually checking whether a light it claimed was turned on
        // really is). Captured here, on the exact tick handle_instance_
        // tools() (inside poll_second_guess_call(), tools.cpp's own
        // is_ready_for_tools gate) is about to dispatch and clear
        // last_received.tool_calls - see second_guess_actions_taken's own
        // comment (sidetrack.h). Must match that gate's !is_processing
        // check exactly, not just last_received.complete: send() (ai_root.cpp)
        // sets complete=true before it returns, but is_processing only
        // flips false slightly later, once the spawned thread's next line
        // runs - during that narrow gap this would otherwise re-capture
        // the same names on every tick that lands in it, since neither
        // is_processing nor tool_calls has changed yet.
        if (!SIDETRACK_CHAT_INSTANCE->is_processing && SIDETRACK_CHAT_INSTANCE->last_received.complete && !SIDETRACK_CHAT_INSTANCE->last_received.tool_calls.empty())
        {
            for (const ToolCall& tc : SIDETRACK_CHAT_INSTANCE->last_received.tool_calls)
                second_guess_actions_taken.push_back(tc.name);
        }
        if (!poll_second_guess_call(io_worker, *SIDETRACK_CHAT_INSTANCE, comms, tools_list, tool_worker, system))
        {
            return; // still working - try again next tick, do nothing else this one
        }
        second_guess_stage = 4;
    }
    else if (second_guess_stage == 4)
    {
        // Structured reply (SECOND_GUESS_RESULT_FORMAT, above) - guaranteed
        // valid-JSON-shaped by Ollama's own constrained decoding, not text
        // to search for a marker in. Replaces the old leading/trailing
        // "DONE" matching, which kept missing real replies (explanation
        // first, marker last - found live 2026-09-24, a review self-chained
        // 10 times straight without ever being recognized as done).
        // needs_correction defaults true on a parse failure - constrained
        // output should make that rare, and treating an unreadable answer
        // as "needs a look" is the safer failure direction on its own, but
        // SECOND_GUESS_MAX_CHAIN (sidetrack.h) still bounds the worst case
        // either way.
        bool needs_correction = true;
        try
        {
            json parsed = json::parse(SIDETRACK_CHAT_INSTANCE->last_received.response);
            needs_correction = parsed.at("needs_correction").get<bool>();
        }
        catch (const std::exception& e)
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", std::string("DONE-check reply wasn't valid structured JSON, treating as needs_correction: ") + e.what());
        }

        // Either exit here skips stage 6 (the DONE-check call itself can
        // still have dispatched a real tool call while forming its answer
        // - e.g. checking a timer before deciding "DONE" - see stage 3's
        // own comment) - same "a real action is never silent" rule stage 6
        // applies, just inlined here since there's no later stage to reach.
        if (!SIDETRACK_CHAT_INSTANCE->last_received.complete)
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "interrupted during the DONE check - nothing to add");
            commit_action_only_note(main_instance, second_guess_actions_taken);
            second_guess_actions_taken.clear();
            second_guess_stage = 100;
        }
        else if (!needs_correction)
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "DONE - nothing more needed");
            commit_action_only_note(main_instance, second_guess_actions_taken);
            second_guess_actions_taken.clear();
            second_guess_stage = 100;
        }
        else
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "not done - asking it to say/do what's needed");
            // Streaming back on for this one - this is the real content the
            // user should actually see/hear, unlike the DONE-check above.
            SIDETRACK_CHAT_INSTANCE->PROPS.stream_output = true;
            // This prompt follows stage 4's structured-output DONE-check
            // reply (SECOND_GUESS_RESULT_FORMAT, above) in the same
            // conversation and streams straight into the real, shared comms,
            // so it is spoken. A plain-text follow-up right after a JSON turn
            // can imitate that turn's shape - heard over TTS once, 2026-09-29
            // - hence the explicit "reply in plain text". The first guard for
            // that, "Answer in plain sentences, not JSON.", also cut how often
            // a correction actually called a tool (2-3 of 6 against 5-6 of 6
            // without it, tested straight against Ollama, 2026-10-28): told
            // only to answer in sentences, the model narrates "let me fix
            // that" instead of acting. Naming the action path next to the
            // text path keeps both.
            //
            // The wording alone doesn't stop it: the model still sometimes
            // answers this prompt with a copy of the JSON verdict above -
            // {"needs_correction":false} streamed to the screen/TTS and
            // committed to the main history as a real reply (8 lines in ron's
            // chat logs 30-31 Oct; reproduced straight against Ollama, 2 of 60
            // with the JSON turn in the conversation, 0 of 60 without it). So
            // the thing it imitates is replaced here, in this instance's own
            // private history only, with a plain sentence saying the same.
            // The instance isn't processing (poll_second_guess_call() joined
            // its thread), so no lock is needed, same as stage 2's pushes.
            if (!SIDETRACK_CHAT_INSTANCE->history.empty())
            {
                Message& verdict = SIDETRACK_CHAT_INSTANCE->history.back();
                if (verdict.role == "assistant" && verdict.tool_calls.empty())
                {
                    verdict.content = "Review result: this reply needs correction.";
                }
            }

            comms.INPUT_FROM_USER.set("Go ahead - correct what was wrong, or actually follow through on "
                                     "what you already claimed. Nothing beyond that. If it needs an "
                                     "action, use your tools; otherwise reply in plain text.");
            start_second_guess_call(*SIDETRACK_CHAT_INSTANCE, comms, tool_worker);
            second_guess_stage = 5;
        }
    }
    else if (second_guess_stage == 5)
    {
        // Waiting on the second ("say/do it") call - same shape as stage 3,
        // including the same action-capture step (see its own comment,
        // including why !is_processing has to be checked too).
        if (!SIDETRACK_CHAT_INSTANCE->is_processing && SIDETRACK_CHAT_INSTANCE->last_received.complete && !SIDETRACK_CHAT_INSTANCE->last_received.tool_calls.empty())
        {
            for (const ToolCall& tc : SIDETRACK_CHAT_INSTANCE->last_received.tool_calls)
                second_guess_actions_taken.push_back(tc.name);
        }
        if (!poll_second_guess_call(io_worker, *SIDETRACK_CHAT_INSTANCE, comms, tools_list, tool_worker, system))
        {
            return;
        }
        second_guess_stage = 6;
    }
    else if (second_guess_stage == 6)
    {
        // Commit whatever came back onto the real conversation. An
        // interrupted/incomplete answer still gets kept, marked with "..."
        // to show it was cut short, rather than discarded outright.
        std::string answer = SIDETRACK_CHAT_INSTANCE->last_received.response;
        if (!SIDETRACK_CHAT_INSTANCE->last_received.complete)
        {
            answer += "...";
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "interrupted mid-answer - keeping partial response");
        }

        // A real action (second_guess_actions_taken, sidetrack.h) must
        // never go unmentioned just because the accompanying spoken text
        // was empty - a tool this instance calls has real side effects
        // (the real tool_worker/comms, same as the main chat itself uses),
        // so silently taking one with nothing in the visible conversation
        // to explain it is the actual bug this whole block exists to
        // avoid. Falls back to a plain, honest note naming what was
        // called when there's no answer text to fold it into.
        if (answer.empty() && !second_guess_actions_taken.empty())
        {
            answer = "(Took action on review: " + join_strings(second_guess_actions_taken, ", ") + ".)";
        }

        if (!answer.empty())
        {
            Message followup;
            followup.role = "assistant";
            followup.content = answer;
            followup.consolidation_level = 0;
            {
                std::lock_guard<std::mutex> lock(history_mutex);
                main_instance.history.push_back(followup);
            }
            main_instance.save_history();
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "committed follow-up to main history");
        }
        else
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-second-guess", "empty answer - nothing committed");
        }

        second_guess_actions_taken.clear();

        second_guess_stage = 100;
    }

    // Thinking is never saved anywhere - SIDETRACK_CHAT_INSTANCE->last_received.
    // thinking never reaches main_instance.history. It does still reach the
    // screen: comms.INPUT_FROM_THINKING is the same field IO_WORKER_CLASS
    // already drains for the main chat (exchange()/thread_main(),
    // io_worker.cpp) - since second-guess reuses that same comms rather
    // than a separate one, no extra wiring is needed for it to show up
    // there too.
}


// Runs every PERSISTENT_CHECK_INTERVAL regardless of activity - no stage
// machine, just a periodic safety check. If history has grown too large
// (e.g. because consolidation isn't keeping up), wipe it the same way
// run_clear_context() does.
void SIDETRACK_CLASS::persistent_time_checks(ai_root& main_instance)
{
    if (PERSISTENT_CHECK_TIMER.is_ready())
    {
        PERSISTENT_CHECK_TIMER.set(PERSISTENT_CHECK_INTERVAL);

        bool too_big = false;
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            too_big = main_instance.history.size() > MAX_CONTEXT_SIZE;
        }

        if (too_big)
        {
            // Same wipe as run_clear_context() - keep only protected
            // (consolidation_level < 0) messages. The goal and status slots
            // describe the conversation that was just erased, so they go too
            // (no recap here: this is the safety net, not a normal end).
            main_instance.clear_history_keep_protected();
            main_instance.clear_protected_slot(memory_inserts::SLOT_GOAL);
            main_instance.clear_protected_slot(memory_inserts::SLOT_STATUS);
            main_instance.save_history();
        }
    }
}

void SIDETRACK_CLASS::run_consolidation(ai_root& main_instance)
{
    if (consolidation_stage == 0)
    {
        IDLE_WAIT_TIMER_FOR_CONSOLIDATION.set(IDLE_WAIT_TIME_FOR_CONSOLIDATION);
        consolidation_stage = 1;
    }
    else if (consolidation_stage == 1)
    {
        // Also gated on second_guess_stage == 100 (its fully-idle resting
        // state, run_second_guess()) - stage 2 below reuses the exact same
        // shared SIDETRACK_CHAT_INSTANCE run_second_guess() owns for the
        // whole span of its own review cycle, not just while its
        // background chat_thread is literally mid-request - the gap
        // between second-guess's own two calls (chat_thread finished, but
        // it hasn't yet decided on/started the next one) is just as
        // unsafe, since consolidation's own stage 2 clears/reconfigures
        // that instance synchronously, on this same main thread. Real
        // cross-thread collision confirmed live: a second-guess review's
        // own follow-up call ended up dispatched under consolidation's
        // clobbered state/label, with a real tool call - set_hue_light -
        // firing off already-corrupted context. No new mutex needed -
        // second_guess_stage only ever changes from this same main
        // thread's own tick, so a plain int comparison is enough to keep
        // the two from ever touching the instance at the same time.
        if (IDLE_WAIT_TIMER_FOR_CONSOLIDATION.is_ready() && second_guess_stage == 100)
        {
            consolidation_stage = 2; // ready to consolidate
        }
    }
    else if (consolidation_stage == 2)
    {
        // Working set copied out of main_instance.history - read-only source
        // for everything below, thrown away when this stage finishes. Never
        // mutated in place; consolidated_history (built further down) is
        // the only thing that ever gets written back.
        std::vector<Message> working_history;
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            working_history = main_instance.history;
        }

        // Copy over only what a throwaway summarizer needs to hit the same
        // model/server as the real conversation - not a blind PROPS = ...
        // struct copy. A full copy would also drag over LOAD_SAVE_HISTORY_
        // ON_DISK=true and the real OLLI_DIRECTORY, silently overwriting the
        // real history.json with this scratch instance's own history - the
        // exact bug documented in the old create()'s comment above (the #if
        // 0 block). SIDETRACK_CHAT_INSTANCE stays in its dumbest form here:
        // no thinking, no streaming, no disk saves, no tools.
        SIDETRACK_CHAT_INSTANCE->PROPS.model = main_instance.PROPS.model;
        SIDETRACK_CHAT_INSTANCE->PROPS.backend = main_instance.PROPS.backend;
        SIDETRACK_CHAT_INSTANCE->PROPS.host = main_instance.PROPS.host;
        SIDETRACK_CHAT_INSTANCE->PROPS.port = main_instance.PROPS.port;
        SIDETRACK_CHAT_INSTANCE->PROPS.use_thinking = false;
        SIDETRACK_CHAT_INSTANCE->PROPS.stream_output = false;
        SIDETRACK_CHAT_INSTANCE->PROPS.LOAD_SAVE_HISTORY_ON_DISK = false;

        // Distinguishes this instance's own send()-logged messages
        // (DEBUG_LOG_CLASS::log_message(), called unconditionally inside send(),
        // ai_root.cpp) from second-guess's use of the same
        // SIDETRACK_CHAT_INSTANCE in debug_full_history.txt - both used to
        // log under one generic "sidetrack" label, impossible to tell apart.
        SIDETRACK_CHAT_INSTANCE->debug_label = "sidetrack-consolidate";
        DEBUG_LOG_CLASS::instance().log_event("sidetrack-consolidate", "pass started");

        // Fresh scratch history, seeded with one protected (level -1)
        // instruction message - the "persona" for this throwaway instance,
        // survives every clear_history_keep_protected() call below so each
        // level's consolidation pass starts from the same instructions
        // without re-stating them.
        SIDETRACK_CHAT_INSTANCE->clear_history();
        {
            Message consolidation_instructions;
            consolidation_instructions.role = "system";
            consolidation_instructions.content =
                "You are a summarization assistant. You will be given a batch "
                "of conversation messages. Merge them into a single concise "
                "message that preserves the key facts, decisions, and the "
                "user's overall intent. Respond with only the summary - no "
                "preamble, no meta-commentary.";
            consolidation_instructions.consolidation_level = -1;
            SIDETRACK_CHAT_INSTANCE->history.push_back(consolidation_instructions);
        }

        // 1. Bucket every message by consolidation_level - protected
        //    (level < 0) messages are set aside untouched, same as
        //    clear_history_keep_protected() treats them elsewhere.
        std::vector<Message> protected_messages;
        std::vector<std::vector<Message>> levels;
        for (const Message& msg : working_history) {
            if (msg.consolidation_level < 0) {
                protected_messages.push_back(msg);
                continue;
            }
            size_t level = static_cast<size_t>(msg.consolidation_level);
            if (level >= levels.size()) levels.resize(level + 1);
            levels[level].push_back(msg);
        }
        levels.resize(levels.size() + 1); // headroom for a promotion out of the top level

        // 2. Walk levels oldest-tier-first. A level only gets touched once
        //    it holds more than keep_count messages AND that overflow is at
        //    least trigger_count - at which point the ENTIRE overflow
        //    (however large) is fed to SIDETRACK_CHAT_INSTANCE as one
        //    prompt and squashed into a single summary message, promoted to
        //    the next level up. Not a fixed-size sliding window like the
        //    old implementation - one summary per trigger, whatever the
        //    overflow count happens to be. The newest keep_count messages
        //    in the level are left alone.
        size_t keep_count = static_cast<size_t>(main_instance.PROPS.consolitation_starts_starts_at);
        size_t trigger_count = static_cast<size_t>(main_instance.PROPS.consolitation_sizes);

        // No tools, blank comms - this instance never calls a tool or
        // speaks/displays anything, it only ever answers one summarization
        // prompt at a time.
        COMMS blank_comms;

        for (size_t level = 0; level + 1 < levels.size(); ++level)
        {
            if (levels[level].size() <= keep_count) continue;

            size_t overflow_count = levels[level].size() - keep_count;
            if (overflow_count < trigger_count) continue;

            // Level 0 holds raw conversation, where a "turn" isn't always a
            // fixed 2-message user/assistant pair - a tool-call exchange
            // (user, assistant, tool, DIRECTOR_NOTE, assistant) is 5. An
            // even-count rule assumes strict 2-message alternation and
            // breaks the first time a tool call appears anywhere earlier in
            // the level - the parity shift can still leave the slice ending
            // on a dangling question even at an even count (seen for real:
            // rounding to even alone wasn't enough once a tool exchange was
            // in the mix - see the standalone test's notes). So shrink by
            // content instead of count: never let the slice end on
            // anything but a completed "assistant" turn - a trailing user
            // question, tool result, or DIRECTOR_NOTE all mean "still
            // waiting for a reply," and leaving one dangling confused the
            // model in testing. Levels above 0 hold only our own past
            // promoted summaries (always "system", each a complete
            // standalone unit) - no such pairing exists there, so this only
            // applies to level 0.
            if (level == 0) {
                while (overflow_count > 0 && levels[level][overflow_count - 1].role != "assistant") {
                    --overflow_count;
                }
                if (overflow_count < trigger_count) continue; // shrank below the trigger - wait for more
            }

            // Oldest overflow_count messages in this level are the ones
            // being squashed - the newest keep_count stay at this level.
            // Reset back to just the protected instruction message, then
            // replay these messages onto SIDETRACK_CHAT_INSTANCE's own
            // history so the model reads a genuine multi-turn transcript
            // instead of one flattened text blob - with two exceptions,
            // both because "tool" and DIRECTOR_NOTE messages don't mean
            // anything replayed out of their original context: a "tool"
            // message has no meaning to the API without the preceding
            // assistant tool_calls entry we're not replaying, so it gets
            // relabeled to "user" with a plain-text marker instead; a
            // DIRECTOR_NOTE (also "system") is redundant with the "tool"
            // message right before it (integrate_tool_result(), ai_root.cpp,
            // embeds the exact same raw result verbatim) so it's dropped
            // rather than doubling up on the same fact. Anything else
            // tagged "system" here is our own past promoted summary, not a
            // DIRECTOR_NOTE - replayed unchanged, same as user/assistant.
            // Safe without history_mutex here: this instance's history has
            // no concurrent writer - everything in this stage runs
            // synchronously on the main thread (see the still-open
            // sync-vs-threaded question).
            SIDETRACK_CHAT_INSTANCE->clear_history_keep_protected();
            for (size_t i = 0; i < overflow_count; ++i) {
                const Message& msg = levels[level][i];
                if (msg.role == "tool") {
                    Message flattened;
                    flattened.role = "user";
                    flattened.content = "[Tool result]: " + msg.content;
                    SIDETRACK_CHAT_INSTANCE->history.push_back(flattened);
                } else if (starts_with(msg.content, "[DIRECTOR_NOTE]")) {
                    // Any role: old histories saved these as "system", new
                    // ones (integrate_tool_result(), 2026-11-18) as "user".
                    continue; // redundant with the "tool" message right before it
                } else {
                    SIDETRACK_CHAT_INSTANCE->history.push_back(msg);
                }
            }

            DEBUG_LOG_CLASS::instance().log_event("sidetrack-consolidate",
                "squashing " + std::to_string(overflow_count) + " messages at level " + std::to_string(level));

            // Sent as "user", not "system": the model's template moves every
            // system message to the very top, which left this request
            // unasked at the end of the transcript - the model repeated its
            // own last reply, and that was saved as the summary.
            blank_comms.INPUT_FROM_USER.set("Summarize the conversation above. Do not answer or continue it. "
                "Write one short paragraph with the key facts about the user, any decisions or plans, "
                "and what the user asked for.");
            SIDETRACK_CHAT_INSTANCE->send(nullptr, blank_comms, "user");

            std::string summary_text = SIDETRACK_CHAT_INSTANCE->last_received.response;
            if (SIDETRACK_CHAT_INSTANCE->last_received.complete && !summary_text.empty())
            {
                levels[level].erase(levels[level].begin(), levels[level].begin() + static_cast<std::ptrdiff_t>(overflow_count));

                Message summary_msg;
                summary_msg.role = "system";
                summary_msg.content = "Summary of previous context: " + summary_text;
                summary_msg.consolidation_level = static_cast<int>(level) + 1;
                levels[level + 1].push_back(summary_msg);
            }
            else
            {
                // If the LLM call failed or produced nothing, leave this
                // level's messages untouched - it'll be retried next time
                // consolidation runs.
                DEBUG_LOG_CLASS::instance().log_event("sidetrack-consolidate",
                    "level " + std::to_string(level) + " squash failed/empty - left untouched, will retry later");
            }
        }

        // 3. Flatten back into one chronological vector: protected messages
        //    first, then oldest (highest level) down to newest (level 0) -
        //    same ordering the old consolidate() rebuilt.
        std::vector<Message> consolidated_history;
        consolidated_history.insert(consolidated_history.end(), protected_messages.begin(), protected_messages.end());
        for (size_t level = levels.size(); level-- > 0; ) {
            consolidated_history.insert(consolidated_history.end(), levels[level].begin(), levels[level].end());
        }

        main_instance.replace_history(consolidated_history);
        main_instance.save_history();

        DEBUG_LOG_CLASS::instance().log_event("sidetrack-consolidate",
            "pass finished - " + std::to_string(consolidated_history.size()) + " messages remain");

        consolidation_stage = 100;
    }
}

void SIDETRACK_CLASS::force_consolidation(ai_root& main_instance)
{
    consolidation_stage = 2;
    run_consolidation(main_instance);
}

// After IDLE_WAIT_TIME_FOR_CONTEXT_CLEAR of quiet the conversation is erased, and the goal and status slots (-4, -5)
// that described it go with it. Just before that, one model call writes a short recap of the conversation into slot -6, so
// the next conversation starts with "last time you talked about...". The recap replaces the previous one; if there was
// too little to recap, or the answer is unusable or says nothing is worth keeping, the old recap stays.
//   0 arm the idle timer   1 wait for it
//   2 enough conversation to recap? start the call (too little: go straight to 4)
//   3 wait for the call    4 erase, remove -4 and -5, install -6    100 done
// Activity (check() puts the stage back to 0) while the call is running stops it: its answer would be stale.
void SIDETRACK_CLASS::run_clear_context(ai_root& main_instance)
{
    if (recap_state == 1 && context_clear_stage != 3)
    {
        RECAP_CHAT->stop();
        recap_state = 2;
        recap_has_answer = false;
        DEBUG_LOG_CLASS::instance().log_event("sidetrack-recap", "activity during generation - discarding");
    }
    if (recap_state == 2)
    {
        if (RECAP_CHAT->is_processing) return; // still ending - next tick
        if (RECAP_CHAT->chat_thread.joinable()) RECAP_CHAT->chat_thread.join();
        recap_state = 0;
    }

    if (context_clear_stage == 0)
    {
        IDLE_WAIT_TIMER_FOR_CONTEXT_CLEAR.set(IDLE_WAIT_TIME_FOR_CONTEXT_CLEAR);
        context_clear_stage = 1;
    }
    else if (context_clear_stage == 1)
    {
        if (IDLE_WAIT_TIMER_FOR_CONTEXT_CLEAR.is_ready())
        {
            context_clear_stage = 2; // ready to clear context
        }
    }
    else if (context_clear_stage == 2)
    {
        recap_has_answer = false;
        const memory_inserts::JOB& job = memory_inserts::recap_job();
        memory_inserts::CONVERSATION conversation;
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            conversation = memory_inserts::build_conversation(main_instance.history, job.user_only, 40, 8000);
        }
        if (!memory_inserts::enough(conversation, job.user_only))
        {
            context_clear_stage = 4; // nothing worth a recap - just erase
        }
        else
        {
            prepare_json_chat(RECAP_CHAT, main_instance, "sidetrack-recap", job.instructions);
            recap_comms.INPUT_FROM_USER.set(memory_inserts::question(conversation));
            start_second_guess_call(*RECAP_CHAT, recap_comms, nullptr, memory_inserts::result_format());
            recap_state = 1;
            context_clear_stage = 3;
        }
    }
    else if (context_clear_stage == 3)
    {
        if (RECAP_CHAT->is_processing) return; // still working - next tick
        if (RECAP_CHAT->chat_thread.joinable()) RECAP_CHAT->chat_thread.join();
        recap_state = 0;
        recap_has_answer = RECAP_CHAT->last_received.complete;
        context_clear_stage = 4;
    }
    else if (context_clear_stage == 4)
    {
        memory_inserts::RESULT recap;
        if (recap_has_answer)
        {
            recap = memory_inserts::parse_result(trim(RECAP_CHAT->last_received.response), memory_inserts::MAX_RECAP_CHARS);
        }
        recap_has_answer = false;

        // Wipe everything except protected (consolidation_level < 0)
        // messages - e.g. the persona/opening prompt. clear_history_keep_
        // protected() locks history_mutex itself: main_instance.history is
        // the same vector chat_thread's own send() (ai_root.cpp) pushes into
        // under that same mutex while a response is still streaming.
        main_instance.clear_history_keep_protected();

        // The goal and status describe the conversation that was just erased.
        main_instance.clear_protected_slot(memory_inserts::SLOT_GOAL);
        main_instance.clear_protected_slot(memory_inserts::SLOT_STATUS);

        if (recap.useful)
        {
            Message note;
            note.role = "system";
            note.content = memory_inserts::recap_job().prefix + recap.text;
            main_instance.set_protected_slot(memory_inserts::SLOT_RECAP, note);
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-recap", "installed slot -6: " + recap.text);
        }
        else
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-recap", "no recap this time - keeping the old one, if any");
        }
        main_instance.save_history();

        context_clear_stage = 100;
    }
}


// Keeps history slot -2 ("what is known about the user") up to date. The
// source is a plain-English notes file the user writes by hand,
// <profile>/collection/For_Olli/about_the_user.txt (created empty by create()); after
// the chat has sat unchanged for IDLE_WAIT_TIME_FOR_ABOUT_USER, a separate chat
// instance condenses it into one paragraph, which is put into the -2 slot
// (replace if it is already there, insert if not - ai_root::
// set_protected_slot()). Nothing is sent or spoken: it only changes history,
// so the next real request carries it. Consolidation and the context clear
// both skip negative levels, so it survives them. Runs again after the next
// bit of activity plus another idle wait; the wording may differ slightly
// each time, which is fine. Parked at 100 it also starts over after ABOUT_USER_REPEAT_INTERVAL (30 minutes), so a notes file edited while nothing is typed is picked up (still after the 5-minute idle wait). A blank or missing file, an interrupted call or
// an empty answer leaves whatever -2 is there alone.
//   0 arm the idle timer   1 wait for it   2 read the file, start the call
//   3 wait for the call    4 install      100 done (until activity, or the 30-minute repeat)
//   5 aborted by activity: wait for the call to end, then back to 0
void SIDETRACK_CLASS::run_about_user(ai_root& main_instance)
{
    // Any change to history is activity: restart the wait, and abort a call
    // that is still running (its result would be stale, and a reply is about
    // to need the model). Our own insert below updates this baseline so it is
    // not mistaken for activity.
    if (main_instance.history.size() != ABOUT_USER_PREVIOUS_HISTORY_SIZE)
    {
        ABOUT_USER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
        if (about_user_stage == 3)
        {
            ABOUT_USER_CHAT->stop();
            about_user_stage = 5;
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-about-user", "activity during generation - discarding");
        }
        else if (about_user_stage != 5)
        {
            about_user_stage = 0;
        }
    }

    // Parked at 100: start over after ABOUT_USER_REPEAT_INTERVAL (the idle wait below still applies first).
    if (about_user_stage == 100)
    {
        if (!about_user_repeat_armed)
        {
            ABOUT_USER_REPEAT_TIMER.set(ABOUT_USER_REPEAT_INTERVAL);
            about_user_repeat_armed = true;
        }
        else if (ABOUT_USER_REPEAT_TIMER.is_ready())
        {
            about_user_repeat_armed = false;
            about_user_stage = 0;
        }
    }
    else
    {
        about_user_repeat_armed = false;
    }

    if (about_user_stage == 0)
    {
        IDLE_WAIT_TIMER_FOR_ABOUT_USER.set(IDLE_WAIT_TIME_FOR_ABOUT_USER);
        about_user_stage = 1;
    }
    else if (about_user_stage == 1)
    {
        if (IDLE_WAIT_TIMER_FOR_ABOUT_USER.is_ready()) about_user_stage = 2;
    }
    else if (about_user_stage == 2)
    {
        std::string notes;
        {
            std::ifstream notes_file(main_instance.PROPS.OLLI_DIRECTORY / "collection" / "For_Olli" / "about_the_user.txt");
            std::stringstream buffer;
            buffer << notes_file.rdbuf();
            notes = buffer.str();
        }
        if (notes.size() > 20000) notes.resize(20000); // sanity cap on the prompt
        if (trim(notes).empty())
        {
            about_user_stage = 100; // nothing to summarize - leave any existing -2 alone
            return;
        }

        // Created the first time it is needed. No tools, never streams
        // anywhere, never saves history to disk.
        if (!ABOUT_USER_CHAT)
        {
            ABOUT_USER_CHAT = main_instance.make_sibling();
            std::vector<std::unique_ptr<TOOL_BASE>> no_tools;
            ABOUT_USER_CHAT->debug_label = "sidetrack-about-user";
            ABOUT_USER_CHAT->open(no_tools, main_instance.PROPS);
        }
        ABOUT_USER_CHAT->PROPS.backend = main_instance.PROPS.backend; // made once, so follow any switch here
        ABOUT_USER_CHAT->PROPS.model = main_instance.PROPS.model;
        ABOUT_USER_CHAT->PROPS.use_thinking = false;
        ABOUT_USER_CHAT->PROPS.stream_output = false;
        ABOUT_USER_CHAT->PROPS.stream_thinking = false;

        ABOUT_USER_CHAT->clear_history();
        Message instructions;
        instructions.role = "system";
        instructions.content =
            "You condense a person's own notes about themselves into one short paragraph "
            "(under about 120 words) of plain sentences. Keep what is most worth remembering "
            "about them: preferences, where they live, personal facts. Use only what the notes "
            "say - never add, guess or embellish. Reply with only the paragraph: no preamble, "
            "no lists, no formatting.";
        instructions.consolidation_level = -1;
        ABOUT_USER_CHAT->history.push_back(instructions);

        about_user_comms.INPUT_FROM_USER.set("Here are the notes:\n\n" + notes + "\n\nWrite the paragraph now.");
        DEBUG_LOG_CLASS::instance().log_event("sidetrack-about-user", "generation started");
        start_second_guess_call(*ABOUT_USER_CHAT, about_user_comms, nullptr);
        about_user_stage = 3;
    }
    else if (about_user_stage == 3 || about_user_stage == 5)
    {
        if (ABOUT_USER_CHAT->is_processing) return; // still working - next tick
        if (ABOUT_USER_CHAT->chat_thread.joinable()) ABOUT_USER_CHAT->chat_thread.join();
        about_user_stage = (about_user_stage == 3) ? 4 : 0;
    }
    else if (about_user_stage == 4)
    {
        std::string paragraph = trim(ABOUT_USER_CHAT->last_received.response);
        if (!ABOUT_USER_CHAT->last_received.complete || paragraph.empty())
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-about-user", "no usable paragraph - keeping the current one");
            about_user_stage = 100;
            return;
        }

        Message about;
        about.role = "system";
        about.content = "What is known about the user, in case it helps:\n" + paragraph;
        main_instance.set_protected_slot(-2, about);
        main_instance.save_history();

        // An insert makes history one longer. Tell the other watchers of
        // history's size that this is not activity (second-guess would
        // otherwise re-review the last reply; check()'s own baseline is
        // refreshed at the end of every tick).
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            ABOUT_USER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            SECOND_GUESS_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
        }

        DEBUG_LOG_CLASS::instance().log_event("sidetrack-about-user", "installed slot -2: " + paragraph);
        about_user_stage = 100;
    }
}



// Subcon's quick note: history slot -3. While subcon has notes waiting for the user, this slot says so and nudges the
// model to deliver them at a natural moment; when none are waiting the slot is removed. Nothing is sent or spoken: it
// only changes history, so the next real request carries it. The levels are IDs, not positions (protected_slots.h) -
// this slot works with or without the -2 "about the user" slot.
//
// How it learns: it calls subcon's peek_subcon_notes through tool_worker - the same path the model's own remote tool
// calls take - and reads the JSON answer ({"pending": N, "notes": [{"label", "urgency", ...}]}). Subcon never pushes
// anything to olli; the peek marks nothing delivered. The nudge carries only topics (task labels), never the facts: the
// facts reach the user only through get_subcon_notes, word for word, which also clears the count and so, at the next
// check, removes this slot. No subcon connected -> no call is made (a call for a missing tool would only be an error)
// and any old slot is removed, since get_subcon_notes would not work either. A failed or garbled answer changes nothing.
//
// A stage machine like the other sidetrack routines: any change to history is activity and starts it over from 0.
//   0 arm the poll timer       1 wait for it (and for no reply to be in progress)
//   2 is subcon connected? send the peek call (no subcon: remove any old slot, go to 100)
//   3 wait for the answer (20 s limit)    4 apply: install, update or remove slot -3
//   100 done - parked until the chat changes (activity puts it back to 0), or until the 30-minute repeat
// After stage 4 this PARKS at 100 like the other routines. Unlike second-guess, consolidation and the context clear,
// it repeats: 30 minutes after parking it starts over at 0, so a note that arrived while nothing was typed still gets
// its slot (the same repeat the -2 paragraph has). Activity restarts it sooner.
void SIDETRACK_CLASS::run_subcon_note(ai_root& main_instance, TOOL_WORKER_CLASS* tool_worker)
{
    if (tool_worker == nullptr) return;

    // Any change to history is activity: start over, and drop a call that is still out (its answer would be stale).
    // Our own insert/removal below updates this baseline so it is not mistaken for activity.
    if (main_instance.history.size() != SUBCON_NOTE_PREVIOUS_HISTORY_SIZE)
    {
        SUBCON_NOTE_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
        if (subcon_note_stage == 3) tool_worker->abandon_call(subcon_note_call_id);
        subcon_note_stage = 0;
    }

    // Parked at 100: check again after SUBCON_NOTE_REPEAT_INTERVAL (so a note that arrived while nothing was typed
    // still gets its slot), going through the normal short wait first.
    if (subcon_note_stage == 100)
    {
        if (!subcon_note_repeat_armed)
        {
            SUBCON_NOTE_REPEAT_TIMER.set(SUBCON_NOTE_REPEAT_INTERVAL);
            subcon_note_repeat_armed = true;
        }
        else if (SUBCON_NOTE_REPEAT_TIMER.is_ready())
        {
            subcon_note_repeat_armed = false;
            subcon_note_stage = 0;
        }
    }
    else
    {
        subcon_note_repeat_armed = false;
    }

    if (subcon_note_stage == 0)
    {
        SUBCON_NOTE_POLL_TIMER.set(SUBCON_NOTE_POLL_INTERVAL);
        subcon_note_stage = 1;
    }
    else if (subcon_note_stage == 1)
    {
        if (SUBCON_NOTE_POLL_TIMER.is_ready()) subcon_note_stage = 2;
    }
    else if (subcon_note_stage == 2)
    {
        if (main_instance.is_processing) return; // a reply is being written: wait, do not touch the prompt now

        const bool subcon_connected = subcon_note::tool_offered(tool_worker->get_registered_tool_defs(), "peek_subcon_notes");
        if (!subcon_note_tool_state_known || subcon_connected != subcon_note_tool_was_offered)
        {
            // Said once per change (and once at the first look), so "never calls subcon" can never again be a silent state.
            subcon_note_tool_state_known = true;
            subcon_note_tool_was_offered = subcon_connected;
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-subcon-note", subcon_connected ? "peek_subcon_notes is offered - checking subcon for waiting notes" : "peek_subcon_notes is not offered (subcon not connected, or an older subcon)");
        }
        if (!subcon_connected)
        {
            if (main_instance.clear_protected_slot(-3))
            {
                subcon_note_installed_text.clear();
                main_instance.save_history();
                std::lock_guard<std::mutex> lock(history_mutex);
                SUBCON_NOTE_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
                ABOUT_USER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
                SECOND_GUESS_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
                DEBUG_LOG_CLASS::instance().log_event("sidetrack-subcon-note", "subcon is not connected - removed slot -3");
            }
            subcon_note_stage = 100;
            return;
        }

        ToolCall call;
        call.id = "sidetrack_subcon_peek_" + std::to_string(++subcon_note_call_counter) + "_" +
                  std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        call.name = "peek_subcon_notes";
        call.arguments = json::object();
        subcon_note_call_id = call.id;
        subcon_note_call_started = std::chrono::steady_clock::now();
        tool_worker->put_pending_call(call);
        subcon_note_stage = 3;
    }
    else if (subcon_note_stage == 3)
    {
        TOOL_RESULT result;
        if (tool_worker->get_pending_result(subcon_note_call_id, result))
        {
            subcon_note_result = result.response;
            subcon_note_stage = 4;
        }
        else if (std::chrono::duration<double>(std::chrono::steady_clock::now() - subcon_note_call_started).count() > SUBCON_NOTE_CALL_TIMEOUT)
        {
            tool_worker->abandon_call(subcon_note_call_id); // its late answer, if any, is dropped
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-subcon-note", "no answer from subcon in time - leaving slot -3 as it is");
            subcon_note_stage = 100;
        }
    }
    else if (subcon_note_stage == 4)
    {
        // A reply started while the answer was on its way: changing history now would also change the start of the
        // prompt in the middle of it. Throw the answer away and start over (activity would do the same).
        if (main_instance.is_processing)
        {
            subcon_note_stage = 0;
            return;
        }

        const subcon_note::PEEK peek = subcon_note::parse_peek(subcon_note_result);
        if (peek.pending < 0)
        {
            // An error text ("Error: ...") or something unreadable: say so in the debug log, change nothing.
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-subcon-note", "could not read subcon's answer - leaving slot -3 as it is: " + subcon_note_result.substr(0, 200));
            subcon_note_stage = 100;
            return;
        }

        bool changed = false;
        std::string text;
        if (peek.pending == 0)
        {
            changed = main_instance.clear_protected_slot(-3);
            subcon_note_installed_text.clear();
            if (changed) text = "removed (nothing waiting)";
        }
        else
        {
            Message note;
            note.role = "system";
            note.content = subcon_note::build_nudge(peek);
            if (note.content != subcon_note_installed_text)
            {
                main_instance.set_protected_slot(-3, note);
                subcon_note_installed_text = note.content;
                changed = true;
                text = "installed slot -3: " + note.content;
            }
        }

        if (changed)
        {
            main_instance.save_history();
            // An insert or a removal changes history's length. Tell the other watchers of history's size that this is
            // not activity (second-guess would otherwise re-review the last reply, the about-user wait would restart).
            std::lock_guard<std::mutex> lock(history_mutex);
            SUBCON_NOTE_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            ABOUT_USER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            SECOND_GUESS_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-subcon-note", text);
        }

        subcon_note_stage = 100; // parked: activity or the 30-minute repeat starts it over
    }
}



// The remember list: history slot -7. A short list of things worth keeping in mind about the user - dates and reminders coming
// up, preferences, projects - kept by subcon in a text file the user can edit (tools/subcon/remember_list.*). This routine only
// carries it into the conversation: it asks subcon's get_remember_list tool (through tool_worker, the same path the model's own
// remote tool calls take) and installs the answer as a protected slot, written in code from the items (remember_list.h) - the
// model never sees the tool call and cannot change the list. Nothing is sent or spoken: it only changes history, so the next
// real request carries the slot. The slot says the items are background, not instructions.
//
// Unlike the -3 quick note, a subcon that is not connected does NOT remove the slot: the list is still true while subcon
// restarts, and dropping it for a minute would only change the start of every prompt twice. An unreadable answer changes
// nothing either; an empty list removes the slot.
//
// A stage machine like the other sidetrack routines (any change to history is activity and starts it over from 0):
//   0 arm the poll timer       1 wait for it (and for no reply to be in progress)
//   2 is subcon connected? send the call (not connected: leave the slot as it is, go to 100)
//   3 wait for the answer (20 s limit)    4 apply: install, update or remove slot -7
//   100 done - parked until the chat changes, or until the 30-minute repeat (so a hand edit of the file arrives within half an hour)
// Other routines' slot inserts change history's length and so look like activity here: this routine then simply asks once more
// (one cheap call) and, with nothing changed, touches nothing.
void SIDETRACK_CLASS::run_remember_list(ai_root& main_instance, TOOL_WORKER_CLASS* tool_worker)
{
    if (tool_worker == nullptr) return;

    // Any change to history is activity: start over, and drop a call that is still out (its answer would be stale).
    // Our own insert/removal below updates this baseline so it is not mistaken for activity.
    if (main_instance.history.size() != REMEMBER_PREVIOUS_HISTORY_SIZE)
    {
        REMEMBER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
        if (remember_stage == 3) tool_worker->abandon_call(remember_call_id);
        remember_stage = 0;
    }

    // Parked at 100: check again after REMEMBER_REPEAT_INTERVAL, going through the normal short wait first.
    if (remember_stage == 100)
    {
        if (!remember_repeat_armed)
        {
            REMEMBER_REPEAT_TIMER.set(REMEMBER_REPEAT_INTERVAL);
            remember_repeat_armed = true;
        }
        else if (REMEMBER_REPEAT_TIMER.is_ready())
        {
            remember_repeat_armed = false;
            remember_stage = 0;
        }
    }
    else
    {
        remember_repeat_armed = false;
    }

    if (remember_stage == 0)
    {
        REMEMBER_POLL_TIMER.set(REMEMBER_POLL_INTERVAL);
        remember_stage = 1;
    }
    else if (remember_stage == 1)
    {
        if (REMEMBER_POLL_TIMER.is_ready()) remember_stage = 2;
    }
    else if (remember_stage == 2)
    {
        if (main_instance.is_processing) return; // a reply is being written: wait, do not touch the prompt now

        const bool subcon_connected = subcon_note::tool_offered(tool_worker->get_registered_tool_defs(), "get_remember_list");
        if (!remember_tool_state_known || subcon_connected != remember_tool_was_offered)
        {
            // Said once per change (and once at the first look), so "never asks subcon" can never be a silent state.
            remember_tool_state_known = true;
            remember_tool_was_offered = subcon_connected;
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-remember", subcon_connected ? "get_remember_list is offered - asking subcon for the list" : "get_remember_list is not offered (subcon not connected, or an older subcon) - leaving slot -7 as it is");
        }
        if (!subcon_connected)
        {
            remember_stage = 100;
            return;
        }

        ToolCall call;
        call.id = "sidetrack_remember_" + std::to_string(++remember_call_counter) + "_" +
                  std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        call.name = "get_remember_list";
        call.arguments = json::object();
        remember_call_id = call.id;
        remember_call_started = std::chrono::steady_clock::now();
        tool_worker->put_pending_call(call);
        remember_stage = 3;
    }
    else if (remember_stage == 3)
    {
        TOOL_RESULT result;
        if (tool_worker->get_pending_result(remember_call_id, result))
        {
            remember_result = result.response;
            remember_stage = 4;
        }
        else if (std::chrono::duration<double>(std::chrono::steady_clock::now() - remember_call_started).count() > REMEMBER_CALL_TIMEOUT)
        {
            tool_worker->abandon_call(remember_call_id); // its late answer, if any, is dropped
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-remember", "no answer from subcon in time - leaving slot -7 as it is");
            remember_stage = 100;
        }
    }
    else if (remember_stage == 4)
    {
        // A reply started while the answer was on its way: changing history now would also change the start of the prompt in
        // the middle of it. Throw the answer away and start over (activity would do the same).
        if (main_instance.is_processing)
        {
            remember_stage = 0;
            return;
        }

        const remember_list::LIST list = remember_list::parse_answer(remember_result);
        if (!list.readable)
        {
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-remember", "could not read subcon's answer - leaving slot -7 as it is: " + remember_result.substr(0, 200));
            remember_stage = 100;
            return;
        }

        bool changed = false;
        std::string text;
        const std::string slot_text = remember_list::build_text(list);
        if (slot_text.empty())
        {
            changed = main_instance.clear_protected_slot(remember_list::SLOT);
            remember_installed_text.clear();
            if (changed) text = "removed (the list is empty)";
        }
        else if (slot_text != remember_installed_text)
        {
            Message note;
            note.role = "system";
            note.content = slot_text;
            main_instance.set_protected_slot(remember_list::SLOT, note);
            remember_installed_text = slot_text;
            changed = true;
            text = "installed slot -7 with " + std::to_string(list.items.size()) + " item(s)";
        }

        if (changed)
        {
            main_instance.save_history();
            // An insert or a removal changes history's length. Tell the other watchers of history's size that this is not
            // activity (second-guess would otherwise re-review the last reply, the about-user wait would restart).
            std::lock_guard<std::mutex> lock(history_mutex);
            REMEMBER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            SUBCON_NOTE_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            ABOUT_USER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            SECOND_GUESS_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-remember", text);
        }

        remember_stage = 100; // parked: activity or the 30-minute repeat starts it over
    }
}



// Memory inserts: history slots -4 ("possible goal") and -5 ("how the user seems"), refreshed from the conversation after it
// has been quiet for IDLE_WAIT_TIME_FOR_MEMORY. One routine with a list of sub-jobs (memory_inserts::jobs(), prompts in
// memory_inserts.h) done one after another, back to back: each is one model call that answers {"useful", "text"}. A useful
// answer replaces its slot; "not useful" removes the old slot (the conversation no longer shows a goal); an unusable answer
// or an interrupted call changes nothing. Too little conversation to judge skips the job and leaves its slot alone. Nothing
// is sent or spoken - only history changes, so the next real request carries the slots. Consolidation and the context clear
// both skip negative levels; the context clear removes -4 and -5 itself (run_clear_context()).
//
// Activity is a change in the number of REAL messages (memory_inserts::count_real(): protected slots excluded), so this
// routine's own inserts and the other slot routines' never restart it. Unlike the -2 and -3 routines it does not repeat:
// the conversation only changes through activity. After it changes a slot it moves the other routines' history-size
// baselines, same as they do, so second-guess does not re-review the last reply and the -2/-3 routines do not restart.
//   0 arm the idle timer   1 wait for it (and for no reply in progress)
//   2 start the call for the current sub-job (too little conversation: next sub-job)
//   3 wait for the call    4 apply the answer, then back to 2 for the next sub-job    100 all done, until activity
//   5 aborted by activity: wait for the call to end, then back to 0
void SIDETRACK_CLASS::run_memory_inserts(ai_root& main_instance)
{
    size_t real_count = 0;
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        real_count = memory_inserts::count_real(main_instance.history);
    }
    if (real_count != MEMORY_PREVIOUS_COUNT)
    {
        MEMORY_PREVIOUS_COUNT = real_count;
        memory_job = 0;
        if (memory_stage == 3)
        {
            MEMORY_CHAT->stop();
            memory_stage = 5;
            DEBUG_LOG_CLASS::instance().log_event("sidetrack-memory", "activity during generation - discarding");
        }
        else if (memory_stage != 5)
        {
            memory_stage = 0;
        }
    }

    const std::vector<memory_inserts::JOB>& jobs = memory_inserts::jobs();

    if (memory_stage == 0)
    {
        IDLE_WAIT_TIMER_FOR_MEMORY.set(IDLE_WAIT_TIME_FOR_MEMORY);
        memory_stage = 1;
    }
    else if (memory_stage == 1)
    {
        if (IDLE_WAIT_TIMER_FOR_MEMORY.is_ready() && !main_instance.is_processing) memory_stage = 2;
    }
    else if (memory_stage == 2)
    {
        if (memory_job >= jobs.size())
        {
            memory_stage = 100;
            return;
        }
        const memory_inserts::JOB& job = jobs[memory_job];
        memory_inserts::CONVERSATION conversation;
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            conversation = memory_inserts::build_conversation(main_instance.history, job.user_only, 30, 6000);
        }
        if (!memory_inserts::enough(conversation, job.user_only))
        {
            ++memory_job; // not enough to judge - leave this slot as it is, try the next sub-job
            return;
        }
        prepare_json_chat(MEMORY_CHAT, main_instance, std::string("sidetrack-memory-") + job.key, job.instructions);
        memory_comms.INPUT_FROM_USER.set(memory_inserts::question(conversation));
        start_second_guess_call(*MEMORY_CHAT, memory_comms, nullptr, memory_inserts::result_format());
        memory_stage = 3;
    }
    else if (memory_stage == 3 || memory_stage == 5)
    {
        if (MEMORY_CHAT->is_processing) return; // still working - next tick
        if (MEMORY_CHAT->chat_thread.joinable()) MEMORY_CHAT->chat_thread.join();
        memory_stage = (memory_stage == 3) ? 4 : 0;
    }
    else if (memory_stage == 4)
    {
        const memory_inserts::JOB& job = jobs[memory_job];
        memory_inserts::RESULT answer = memory_inserts::parse_result(trim(MEMORY_CHAT->last_received.response), memory_inserts::MAX_TEXT_CHARS);

        bool changed = false;
        std::string what;
        if (!MEMORY_CHAT->last_received.complete || !answer.ok)
        {
            what = std::string(job.key) + ": no usable answer - keeping the current slot";
        }
        else if (answer.useful)
        {
            Message note;
            note.role = "system";
            note.content = std::string(job.prefix) + answer.text;
            main_instance.set_protected_slot(job.slot, note);
            changed = true;
            what = std::string(job.key) + ": installed slot " + std::to_string(job.slot) + ": " + answer.text;
        }
        else
        {
            changed = main_instance.clear_protected_slot(job.slot);
            what = std::string(job.key) + (changed ? ": nothing clear - removed slot " + std::to_string(job.slot) : ": nothing clear - no slot to remove");
        }

        if (changed)
        {
            main_instance.save_history();
            // An insert or a removal changes history's length - not activity (see this routine's comment).
            std::lock_guard<std::mutex> lock(history_mutex);
            SECOND_GUESS_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            ABOUT_USER_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
            SUBCON_NOTE_PREVIOUS_HISTORY_SIZE = main_instance.history.size();
        }
        DEBUG_LOG_CLASS::instance().log_event("sidetrack-memory", what);

        ++memory_job;
        memory_stage = 2; // next sub-job (stage 2 parks at 100 when the list is done)
    }
}

void SIDETRACK_CLASS::create(const ai_root& main_instance)
{
    // Same backend as the main chat, with a copy of its properties (open()
    // below installs them).
    SIDETRACK_CHAT_INSTANCE = main_instance.make_sibling();

    // Only needed transiently here, for open()'s own tool->configure(*this)
    // pass - not stored as a member (see SIDETRACK_CHAT_INSTANCE's own
    // comment in sidetrack.h). Whatever later calls .send()/.process() on
    // SIDETRACK_CHAT_INSTANCE gets the real tools_list (passed in via
    // check(), not this throwaway one) - see run_second_guess()'s own
    // comment for why.
    std::vector<std::unique_ptr<TOOL_BASE>> tools_list;
    populate_default_tools(tools_list);
    SIDETRACK_CHAT_INSTANCE->debug_label = "sidetrack";
    SIDETRACK_CHAT_INSTANCE->open(tools_list, main_instance.PROPS);

    IDLE_WAIT_TIMER_FOR_CONTEXT_CLEAR.set(IDLE_WAIT_TIME_FOR_CONTEXT_CLEAR);
    PERSISTENT_CHECK_TIMER.set(PERSISTENT_CHECK_INTERVAL);

    // The notes file run_about_user() reads: make sure the folder and an
    // (empty) file exist, so there is something to open and fill in.
    std::error_code ec;
    std::filesystem::path collection_dir = main_instance.PROPS.OLLI_DIRECTORY / "collection" / "For_Olli";
    std::filesystem::create_directories(collection_dir, ec);
    std::filesystem::path about_file = collection_dir / "about_the_user.txt";
    if (!std::filesystem::exists(about_file, ec)) std::ofstream{about_file};
}

void SIDETRACK_CLASS::shutdown()
{
    if (SIDETRACK_CHAT_INSTANCE) SIDETRACK_CHAT_INSTANCE->request_exit();
    if (ABOUT_USER_CHAT) ABOUT_USER_CHAT->request_exit();
    if (MEMORY_CHAT) MEMORY_CHAT->request_exit();
    if (RECAP_CHAT) RECAP_CHAT->request_exit();
}

void SIDETRACK_CLASS::check(IO_WORKER_CLASS& io_worker, ai_root& main_instance, COMMS& comms, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, CLASS_SYSTEM* system)
{
    // I'm trying to keep this function non blocking.

    // A real submission, tool result, or anything else that grows history
    // counts as activity - compared against the size as of the end of
    // last tick (see the update at the bottom of this function), so this
    // doesn't trip itself on the same tick run_clear_context() below does
    // its own wipe.
    if (main_instance.history.size() != PREVIOUS_HISTORY_SIZE)
    {
        consolidation_stage = 0;
        context_clear_stage = 0;
    }


    // Persistent Checks - runs on its own interval, independent of the
    // stages/activity-reset above.
    persistent_time_checks(main_instance);


    // Consolidation Routine
    run_consolidation(main_instance);



    // Clear Context Routine
    run_clear_context(main_instance);


    // Second Guess Routine
    run_second_guess(io_worker, main_instance, comms, tools_list, tool_worker, system);


    // About-the-user paragraph (history slot -2) - must stay above the
    // PREVIOUS_HISTORY_SIZE update below, so its own insert isn't seen as
    // activity next tick.
    run_about_user(main_instance);


    // Subcon's quick note (history slot -3) - same rule as above: before the
    // PREVIOUS_HISTORY_SIZE update, so its own insert/removal is not activity.
    run_subcon_note(main_instance, tool_worker);


    // The remember list (history slot -7) - same rule: before the PREVIOUS_HISTORY_SIZE update.
    run_remember_list(main_instance, tool_worker);


    // Memory inserts (history slots -4 goal, -5 status) - same rule: before the
    // PREVIOUS_HISTORY_SIZE update, and it moves the other baselines itself.
    run_memory_inserts(main_instance);


    // if all stages at 100, do not reset until something happens in main.

    PREVIOUS_HISTORY_SIZE = main_instance.history.size();
}




#endif