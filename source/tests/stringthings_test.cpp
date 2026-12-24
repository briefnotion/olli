// stringthings_test: the two small speech/task helpers in stringthings.cpp. Run with ./stringthings_test.sh
#include "stringthings.h"
#include <cstdio>
#include <string>

static int failures = 0;
static void check(bool ok, const std::string& what) { std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++failures; }

int main()
{
    const size_t none = std::string::npos;
    std::printf("tts_hold_point: a word still arriving is held back\n");
    check(tts_hold_point("re") == 0, "\"re\" is held from the start");
    check(tts_hold_point("Hello re") == 6, "only the last word is held");
    check(tts_hold_point("Hello remember ") == none, "ends in a space: nothing held");
    check(tts_hold_point("Hello world.") == none, "ends in a full stop: nothing held");
    check(tts_hold_point("Say You're") == 4, "an apostrophe is part of the word");
    check(tts_hold_point("") == none, "empty: nothing held");
    check(tts_hold_point("see **bold") == 4, "unclosed bold still held");
    check(tts_hold_point("go [link") == 3, "half-arrived link still held");

    std::printf("is_stop_word: what a typed line must be to stop a task at a pause\n");
    for (const char* s : {"stop", "Stop", "STOP!", "  quit ", "exit.", "cancel", "Stop?"})
        check(is_stop_word(s), std::string("\"") + s + "\" stops");
    for (const char* s : {"", "  ", "stop it now", "bye", "continue", "stopping", "don't stop", "stop stop", "apple", "y"})
        check(!is_stop_word(s), std::string("\"") + s + "\" does not");

    if (failures) { std::printf("FAILED (%d failed)\n", failures); return 1; }
    std::printf("ALL PASSED (0 failed)\n");
    return 0;
}
