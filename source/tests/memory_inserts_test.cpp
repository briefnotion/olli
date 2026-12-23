// Stand-alone test of source/memory_inserts.h (not part of the olli build). From the source/ folder:
//   g++ -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -I../../json/include -o tests/memory_inserts_test tests/memory_inserts_test.cpp && ./tests/memory_inserts_test
#include "../memory_inserts.h"

#include <cstdio>

static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++fails; }
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// A stand-in for Message with just what the header reads.
struct M
{
    std::string role;
    std::string content;
    int consolidation_level = 0;
    std::vector<int> tool_calls;
};

int main()
{
    using namespace memory_inserts;

    std::printf("== the jobs\n");
    check(jobs().size() == 2 && jobs()[0].slot == -4 && jobs()[1].slot == -5 && recap_job().slot == -6, "goal -4, status -5, recap -6");
    check(!jobs()[0].user_only && jobs()[1].user_only && !recap_job().user_only, "only the status job sees the user's words alone");
    check(has(jobs()[0].instructions, "\"useful\"") && has(jobs()[1].instructions, "\"useful\"") && has(recap_job().instructions, "\"useful\""), "every prompt asks for the useful/text JSON");
    check(has(recap_job().instructions, "routine device actions"), "the recap prompt leaves out routine device actions");

    std::printf("== reading the answer\n");
    RESULT r = parse_result(R"({"useful": true, "text": "The user seems to be working on a trip to Tokyo."})", MAX_TEXT_CHARS);
    check(r.ok && r.useful && r.text == "The user seems to be working on a trip to Tokyo.", "a useful answer");
    r = parse_result(R"({"useful": false, "text": "ignored text"})", MAX_TEXT_CHARS);
    check(r.ok && !r.useful && r.text.empty(), "not useful -> no text kept");
    r = parse_result(R"({"useful": true, "text": "   \n  "})", MAX_TEXT_CHARS);
    check(r.ok && !r.useful, "useful with blank text is treated as not useful (never an empty slot)");
    r = parse_result(R"({"useful": true, "text": "a\n\nb\tc"})", MAX_TEXT_CHARS);
    check(r.useful && r.text == "a b c", "newlines and tabs become single spaces");
    check(!parse_result("", MAX_TEXT_CHARS).ok && !parse_result("not json", MAX_TEXT_CHARS).ok && !parse_result("[]", MAX_TEXT_CHARS).ok, "empty, text and an array are not ok");
    check(!parse_result(R"({"text": "x"})", MAX_TEXT_CHARS).ok && !parse_result(R"({"useful": "yes", "text": "x"})", MAX_TEXT_CHARS).ok, "missing or non-boolean useful is not ok");
    r = parse_result(R"({"useful": true})", MAX_TEXT_CHARS);
    check(r.ok && !r.useful, "useful with no text field is not useful");
    r = parse_result(R"({"useful": true, "text": 5})", MAX_TEXT_CHARS);
    check(r.ok && !r.useful, "a non-string text is not useful");
    r = parse_result(std::string(R"({"useful": true, "text": ")") + std::string(1000, 'a') + R"("})", MAX_TEXT_CHARS);
    check(r.useful && r.text.size() == MAX_TEXT_CHARS + 3 && r.text.substr(MAX_TEXT_CHARS) == "...", "a long answer is cut and marked");
    std::string deep(100000, '['); deep += std::string(100000, ']');
    check(!parse_result(deep, MAX_TEXT_CHARS).ok, "deeply nested garbage does not crash");

    std::printf("== cutting text\n");
    std::string accents = "ééééé";   // 2 bytes each
    std::string cut = clean_text(accents, 5);
    check(cut == "éé...", "never stops inside a UTF-8 character");
    check(clean_text("  hello   world \n", 100) == "hello world", "trims and collapses");
    check(clean_text("short", 5) == "short", "exactly at the limit is untouched");

    std::printf("== counting the conversation (protected slots never count)\n");
    std::vector<M> history = {
        {"system", "persona", -1, {}}, {"system", "about", -2, {}},
        {"user", "hello", 0, {}}, {"assistant", "hi", 0, {}}
    };
    check(count_real(history) == 2, "two real messages");
    history.insert(history.begin() + 2, M{"system", "goal", -4, {}});
    check(count_real(history) == 2, "inserting a slot does not change the count");
    history.erase(history.begin() + 1);
    check(count_real(history) == 2, "removing a slot does not change the count");

    std::printf("== building the conversation\n");
    std::vector<M> chat = {
        {"system", "persona", -1, {}},
        {"system", "What is known about the user", -2, {}},
        {"system", "Possible current goal", -4, {}},
        {"system", "older things were talked about", 1, {}},
        {"user", "Can you help me plan a trip to Tokyo?", 0, {}},
        {"assistant", "", 0, {1}},                              // only a tool call
        {"assistant", "Sure. When are you going?", 0, {}},
        {"user", "[DIRECTOR_NOTE]\nThe following raw data was just retrieved", 0, {}},
        {"tool", "Current Lights (3): ...", 0, {}},
        {"assistant", "The lights are on.", 0, {}},
        {"user", "In March.\n\nProbably   two weeks.", 0, {}},
        {"assistant", "Noted.", 0, {}}
    };
    CONVERSATION all = build_conversation(chat, false, 30, 6000);
    check(!has(all.text, "persona") && !has(all.text, "Possible current goal") && !has(all.text, "What is known"), "protected slots are left out");
    check(!has(all.text, "DIRECTOR_NOTE") && !has(all.text, "Current Lights"), "director notes and tool results are left out");
    check(has(all.text, "Earlier summary: older things were talked about"), "an earlier consolidation summary is kept");
    check(has(all.text, "User: In March. Probably two weeks."), "lines are one-line and labelled");
    check(all.user_lines == 2 && all.olli_lines == 3, "line counts: 2 user, 3 Olli (the bare tool call is not a line)");
    check(all.text.find("Tokyo") < all.text.find("March"), "oldest first");
    CONVERSATION mine = build_conversation(chat, true, 30, 6000);
    check(!has(mine.text, "Olli:") && has(mine.text, "User: Can you help") && mine.user_lines == 2 && mine.olli_lines == 0, "user_only shows only the user's lines");
    CONVERSATION two = build_conversation(chat, false, 2, 6000);
    check(has(two.text, "Noted.") && has(two.text, "User: In March") && !has(two.text, "Tokyo"), "max_lines keeps the newest lines");
    CONVERSATION small = build_conversation(chat, false, 30, 80);
    check(small.text.size() <= 120 && has(small.text, "Noted.") && !has(small.text, "Tokyo"), "max_chars keeps the newest within the budget");
    CONVERSATION none = build_conversation(std::vector<M>{}, false, 30, 6000);
    check(none.text.empty() && none.user_lines == 0, "an empty history gives nothing");

    std::printf("== is it enough to analyse?\n");
    check(enough(all, false) && enough(mine, true), "a real conversation is enough");
    CONVERSATION one_hi; one_hi.text = "User: hi\n"; one_hi.user_lines = 1;
    check(!enough(one_hi, false) && !enough(one_hi, true), "one line is not enough");
    CONVERSATION lights; lights.user_lines = 2; lights.olli_lines = 1;
    check(!enough(lights, false) && enough(lights, true), "3 lines are too few for the goal and recap, but 2 user lines do for the status job");
    check(has(question(all), "Here is the conversation:") && has(question(all), "Answer now."), "the user turn wraps the text");

    std::printf("%s\n", fails == 0 ? "all passed" : "FAILED");
    return fails == 0 ? 0 : 1;
}
