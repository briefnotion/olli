#ifndef MEMORY_INSERTS_H
#define MEMORY_INSERTS_H

// The pure half of the "memory inserts" (history slots -4 goal, -5 status, -6 recap): the prompts, reading the model's
// JSON answer, and turning a conversation into the plain text the model is shown. No olli state, no clock, no files -
// so it can be tested on its own (source/tests/memory_inserts_test.cpp). The stage machines that use it are
// SIDETRACK_CLASS::run_memory_inserts() (goal, status) and SIDETRACK_CLASS::run_clear_context() (recap), in sidetrack.cpp.
//
// The slot numbers are IDs, not positions (protected_slots.h): -1 persona, -2 about the user, -3 subcon's quick note,
// then these three.
//
// The functions that read a history are templates on the message type (anything with .role, .content,
// .consolidation_level and .tool_calls), so the test can use a tiny stand-in and sidetrack.cpp the real Message.

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace memory_inserts
{
    constexpr int SLOT_GOAL = -4;
    constexpr int SLOT_STATUS = -5;
    constexpr int SLOT_RECAP = -6;

    constexpr size_t MAX_TEXT_CHARS = 300;       // one insert's sentence(s); the recap is allowed more
    constexpr size_t MAX_RECAP_CHARS = 600;
    constexpr size_t MAX_LINE_CHARS = 600;       // one message, as shown to the model
    constexpr size_t MIN_LINES = 4;              // fewer user+Olli lines than this is not worth analysing
    constexpr size_t MIN_USER_LINES = 2;

    // One analysis that fills one slot. `user_only`: the model is shown only what the user wrote (the status job - it
    // must not read a mood into what Olli did).
    struct JOB
    {
        const char* key;
        int slot;
        bool user_only;
        const char* instructions;
        const char* prefix;        // the slot's text starts with this, then the model's sentence
    };

    // The prompts were written to be strict because a small model will otherwise invent a goal or a mood out of nothing.
    inline const std::vector<JOB>& jobs()
    {
        static const std::vector<JOB> list = {
            {
                "goal", SLOT_GOAL, false,
                R"(You read a conversation between a user and their home assistant, Olli.
Decide whether the user is working toward ONE clear goal right now - for example
planning something, fixing something, writing something, or learning something.

Say so only if the conversation clearly shows it. Do not guess.
Ignore finished one-off requests: lights, the time, the weather, timers, reminders,
small talk. A goal needs more than one message of effort behind it.

Reply with JSON: {"useful": true or false, "text": "..."}
If useful is true, text is ONE sentence, under 30 words, that begins
"The user seems to be working on". If you are not sure, useful is false and text is empty.)",
                "Possible current goal (a guess - it may be wrong): "
            },
            {
                "status", SLOT_STATUS, true,
                R"(You read the user's own messages in a conversation with their home assistant, Olli.
Decide whether the user's words show how they are doing right now: for example tired,
stressed, in a hurry, frustrated, relaxed, happy, unwell, or busy.

Use only what the user actually said. Do not infer it from what Olli did or from
requests such as turning the lights off. A short or blunt message is not a mood.

Reply with JSON: {"useful": true or false, "text": "..."}
If useful is true, text is ONE sentence, under 20 words, that begins "The user seems"
and names the state and what in their words suggests it.
If it isn't clear, useful is false and text is empty.)",
                "How the user seems right now (a guess): "
            }
        };
        return list;
    }

    // Written just before the context clear erases the conversation (SIDETRACK_CLASS::run_clear_context()).
    inline const JOB& recap_job()
    {
        static const JOB job = {
            "recap", SLOT_RECAP, false,
            R"(You read a conversation between a user and their home assistant, Olli, that is about
to be erased. Write a short recap so Olli can pick up next time.

Keep: topics discussed, decisions made, things the user said they would do, things Olli
promised, and anything left unfinished or unanswered.
Leave out: routine device actions (lights, timers, the clock, the weather), tool details,
greetings, and personal facts already in Olli's notes about the user.
Use only what was said - never add or guess.

Reply with JSON: {"useful": true or false, "text": "..."}
text is under 80 words in plain sentences. If nothing is worth keeping, useful is false.)",
            "Last time you and the user talked about: "
        };
        return job;
    }

    // Forces the model's reply into {"useful": bool, "text": string} (constrained decoding, same idea as the second-guess
    // DONE check's format in sidetrack.cpp).
    inline const nlohmann::json& result_format()
    {
        static const nlohmann::json format = {
            {"type", "object"},
            {"properties", {
                {"useful", {{"type", "boolean"}}},
                {"text", {{"type", "string"}}}
            }},
            {"required", nlohmann::json::array({"useful", "text"})}
        };
        return format;
    }

    // Whitespace (including newlines) collapsed to single spaces, ends trimmed, cut to at most max_bytes without splitting
    // a UTF-8 character; "..." added only when something was cut.
    inline std::string clean_text(const std::string& text, size_t max_bytes)
    {
        std::string out;
        bool pending_space = false;
        for (char raw : text)
        {
            const unsigned char c = static_cast<unsigned char>(raw);
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c < 0x20)
            {
                pending_space = !out.empty();
                continue;
            }
            if (pending_space) { out += ' '; pending_space = false; }
            out += static_cast<char>(c);
        }
        if (out.size() <= max_bytes) return out;
        size_t cut = max_bytes;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;   // do not stop inside a character
        out.resize(cut);
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return out + "...";
    }

    struct RESULT
    {
        bool ok = false;           // the answer was valid JSON of the right shape
        bool useful = false;
        std::string text;          // cleaned and cut; empty unless useful
    };

    // Reads the model's answer. Never throws; anything of the wrong shape (not JSON, no "useful", "useful" not a boolean)
    // gives ok = false, which the caller treats as "keep whatever slot is there now". useful with no text counts as not
    // useful, so an empty slot is never installed.
    inline RESULT parse_result(const std::string& answer, size_t max_text_chars)
    {
        RESULT result;
        nlohmann::json parsed = nlohmann::json::parse(answer, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("useful") || !parsed["useful"].is_boolean()) return result;
        result.ok = true;
        std::string text;
        if (parsed.contains("text") && parsed["text"].is_string()) text = clean_text(parsed["text"].get<std::string>(), max_text_chars);
        result.useful = parsed["useful"].get<bool>() && !text.empty();
        if (result.useful) result.text = text;
        return result;
    }

    // How many messages are the conversation itself - not protected slots (level < 0). A slot being inserted or removed
    // never changes this number, so the routine can tell real activity from its own work without help.
    template <class MESSAGES>
    inline size_t count_real(const MESSAGES& history)
    {
        size_t count = 0;
        for (const auto& message : history) if (message.consolidation_level >= 0) ++count;
        return count;
    }

    struct CONVERSATION
    {
        std::string text;
        size_t user_lines = 0;
        size_t olli_lines = 0;
    };

    inline bool starts_with(const std::string& text, const char* start)
    {
        return text.rfind(start, 0) == 0;
    }

    // The newest part of the conversation as plain "User: ..." / "Olli: ..." lines, oldest first, at most max_lines lines
    // and max_chars characters in all. Left out: protected slots, the director's notes, tool results, an assistant turn
    // that only made a tool call - so a month of "lights on, lights off" is just the words around it, never the tool
    // traffic. An older summary (a system message above level 0, left by consolidation) is kept as "Earlier summary:".
    template <class MESSAGES>
    inline CONVERSATION build_conversation(const MESSAGES& history, bool user_only, size_t max_lines, size_t max_chars)
    {
        std::vector<std::string> lines;       // newest first while collecting
        size_t chars = 0;
        CONVERSATION out;
        for (size_t i = history.size(); i > 0 && lines.size() < max_lines; --i)
        {
            const auto& message = history[i - 1];
            if (message.consolidation_level < 0) continue;
            if (starts_with(message.content, "[DIRECTOR_NOTE]")) continue;

            const char* label = nullptr;
            if (message.role == "user") label = "User: ";
            else if (message.role == "assistant" && message.tool_calls.empty()) label = "Olli: ";
            else if (message.role == "system" && message.consolidation_level > 0) label = "Earlier summary: ";
            if (label == nullptr) continue;
            if (user_only && message.role != "user") continue;

            std::string body = clean_text(message.content, MAX_LINE_CHARS);
            if (body.empty()) continue;
            std::string line = std::string(label) + body;
            if (chars + line.size() > max_chars && !lines.empty()) break;

            chars += line.size() + 1;
            lines.push_back(line);
            if (message.role == "user") ++out.user_lines;
            else if (message.role == "assistant") ++out.olli_lines;
        }
        for (size_t i = lines.size(); i > 0; --i) out.text += lines[i - 1] + "\n";
        return out;
    }

    // Enough to be worth a model call? (A user_only conversation has no Olli lines, so it is judged by user lines alone.)
    inline bool enough(const CONVERSATION& conversation, bool user_only)
    {
        if (conversation.user_lines < MIN_USER_LINES) return false;
        return user_only || conversation.user_lines + conversation.olli_lines >= MIN_LINES;
    }

    // What the model is told on the user turn, after its instructions (a system message).
    inline std::string question(const CONVERSATION& conversation)
    {
        return "Here is the conversation:\n\n" + conversation.text + "\nAnswer now.";
    }
}

#endif // MEMORY_INSERTS_H
