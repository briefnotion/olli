#ifndef PROFILE_SETTINGS_H
#define PROFILE_SETTINGS_H

// <profile folder>/settings.json - the one settings file for olli itself (the standalone tools in tools/ keep their own).
//
//   {
//     "ai_backend": "gemini",                 olli's own two settings, as before (helper_olli.cpp)
//     "tool_web_search_apiKey": "...",
//     "keys":  { "gemini": "..." },           the Gemini key (also used by the Google voice)
//     "info":  { ... },                       what info_settings.json held (tools_info.cpp)
//     "tts":   { "piper": { ... },            what tts_piper.json / tts_google.json held (tts_piper.cpp, tts_google.cpp)
//               "google": { ... } }
//   }
//
// Rules this file keeps:
//  - Nothing is ever stripped. A save changes only the keys the caller names and writes back everything else exactly as
//    it was, including old settings nothing reads any more (an old key for a backend you stopped using stays put).
//  - A save never leaves a half-written file: it writes a temp file and renames it into place. The previous good file
//    is kept as settings.json.bak first, and a file that cannot be read is kept as settings.json.damaged.
//  - A file that cannot be read at start-up is replaced, for that run, by settings.json.bak.
//  - The file is made readable by its owner only, because it holds keys.
//  - Settings are read once at start-up, apart from the Gemini key, which is read on every request (a tiny file) so it can
//    be fixed without a restart. Writes happen at start-up (importing old files), when olli first makes its defaults,
//    and at a clean exit - never two at once.

#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace profile_settings
{
    using json = nlohmann::json;

    // The whole file as a JSON object. No file: an empty object. A file that cannot be read: settings.json.bak, else an
    // empty object. `note` (if given) says what happened when it was not a plain read.
    json load(const std::filesystem::path& profile_dir, std::string* note = nullptr);

    // Replaces the file with `data` in the safe way described above. False (and `problem`) if it could not be written.
    bool save(const std::filesystem::path& profile_dir, const json& data, std::string* problem = nullptr);

    // One value inside the file, by path ({"tts", "piper"}). A null json if it is not there.
    json section(const std::filesystem::path& profile_dir, std::initializer_list<const char*> path);

    // Puts `value` at that path, keeping everything else, and saves.
    bool set_section(const std::filesystem::path& profile_dir, std::initializer_list<const char*> path, const json& value, std::string* problem = nullptr);

    // The Gemini key from "keys"/"gemini", whitespace trimmed. Empty if there is none.
    std::string gemini_key(const std::filesystem::path& profile_dir);

    // Copies the old settings files into the sections they now live in - only where that section is missing, and never
    // deleting or changing an old file. info_settings.json -> "info", tts_piper.json -> "tts"/"piper", tts_google.json ->
    // "tts"/"google", gemini_key.txt -> "keys"/"gemini". An old file that cannot be read is skipped. Returns what it copied
    // ("info_settings.json -> info"), empty when there was nothing to do.
    std::vector<std::string> import_old_files(const std::filesystem::path& profile_dir);
}

#endif // PROFILE_SETTINGS_H
