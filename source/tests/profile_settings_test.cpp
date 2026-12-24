// profile_settings_test: the one settings file (profile_settings.h). Build and run with ./profile_settings_test.sh
#include "profile_settings.h"

#include <sys/stat.h>

#include <cstdio>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
using profile_settings::json;

static int failures = 0;
static void check(bool ok, const char* what)
{
    std::printf("  %s   %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static void write(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

static std::string slurp(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: profile_settings_test WORKDIR\n"); return 2; }
    const fs::path work = argv[1];
    fs::remove_all(work);
    int n = 0;
    auto fresh = [&]() { fs::path dir = work / ("p" + std::to_string(++n)); fs::create_directories(dir); return dir; };

    std::printf("load\n");
    {
        fs::path dir = fresh(); std::string note;
        check(profile_settings::load(dir, &note) == json::object() && note.empty(), "no file at all: empty object, no note");
        write(dir / "settings.json", "{\"ai_backend\":\"gemini\",\"old_key\":\"keep me\"}");
        check(profile_settings::load(dir)["old_key"] == "keep me", "a good file is read, unknown keys included");
        write(dir / "settings.json.bak", "{\"ai_backend\":\"ollama\"}");
        write(dir / "settings.json", "this is not json");
        check(profile_settings::load(dir, &note)["ai_backend"] == "ollama" && note.find("settings.json.bak") != std::string::npos, "damaged file: the backup is used and says so");
        write(dir / "settings.json", "[1,2,3]");
        check(profile_settings::load(dir)["ai_backend"] == "ollama", "valid JSON that is not an object counts as damaged");
        fs::remove(dir / "settings.json");
        check(profile_settings::load(dir, &note)["ai_backend"] == "ollama" && !note.empty(), "missing file with a backup: the backup is used");
        write(dir / "settings.json", "garbage"); write(dir / "settings.json.bak", "also garbage");
        check(profile_settings::load(dir, &note) == json::object() && !note.empty(), "both damaged: empty settings, with a note");
    }

    std::printf("save\n");
    {
        fs::path dir = fresh(); std::string problem;
        json data = {{"ai_backend", "gemini"}, {"keys", {{"gemini", "OLDKEY"}, {"other_backend", "STILLHERE"}}}};
        check(profile_settings::save(dir, data, &problem) && problem.empty(), "first save works");
        struct stat info{};
        stat((dir / "settings.json").c_str(), &info);
        check((info.st_mode & 0777) == 0600, "file is readable by its owner only");
        check(!fs::exists(dir / "settings.json.bak"), "no backup yet on the very first save");
        data["ai_backend"] = "ollama";
        profile_settings::save(dir, data);
        check(json::parse(slurp(dir / "settings.json.bak"))["ai_backend"] == "gemini", "second save: the previous file became the backup");
        check(json::parse(slurp(dir / "settings.json"))["ai_backend"] == "ollama", "and the new data is in place");
        check(!fs::exists(dir / "settings.json.tmp") && !fs::exists(dir / "settings.json.bak.tmp"), "no temp files left");
        stat((dir / "settings.json.bak").c_str(), &info);
        check((info.st_mode & 0777) == 0600, "the backup is owner-only too");
        write(dir / "settings.json", "half writ");
        profile_settings::save(dir, data);
        check(slurp(dir / "settings.json.damaged") == "half writ", "an unreadable file is kept as settings.json.damaged");
        check(json::parse(slurp(dir / "settings.json.bak"))["ai_backend"] == "gemini", "and does not replace the good backup");
        check(!profile_settings::save(dir, json::array(), &problem) && !problem.empty(), "saving something that is not an object is refused");
    }

    std::printf("sections\n");
    {
        fs::path dir = fresh();
        write(dir / "settings.json", "{\"ai_backend\":\"gemini\",\"keys\":{\"gemini\":\"  KEY1  \",\"old\":\"OLDKEY\"},\"tts\":{\"piper\":{\"voice\":\"a\"}}}");
        check(profile_settings::section(dir, {"tts", "piper"})["voice"] == "a", "section by path");
        check(profile_settings::section(dir, {"tts", "google"}).is_null() && profile_settings::section(dir, {"nope", "deeper"}).is_null(), "a missing section is null");
        check(profile_settings::gemini_key(dir) == "KEY1", "gemini key is trimmed");
        check(profile_settings::set_section(dir, {"info"}, json{{"home_location", "Here"}}), "set_section saves");
        json after = profile_settings::load(dir);
        check(after["info"]["home_location"] == "Here" && after["keys"]["old"] == "OLDKEY" && after["tts"]["piper"]["voice"] == "a" && after["ai_backend"] == "gemini", "set_section keeps everything else, old keys too");
        check(profile_settings::set_section(dir, {"tts", "google", "voice"}, json("Kore")) && profile_settings::section(dir, {"tts", "google"})["voice"] == "Kore" && profile_settings::section(dir, {"tts", "piper"})["voice"] == "a", "a new nested path is made without touching its neighbour");
        write(dir / "settings.json", "{\"keys\":{\"gemini\":5}}");
        check(profile_settings::gemini_key(dir).empty(), "a key that is not text counts as no key");
    }

    std::printf("import of the old files\n");
    {
        fs::path dir = fresh();
        write(dir / "info_settings.json", "{\"home_location\":\"Eunice\",\"cache_seconds\":600}");
        write(dir / "tts_piper.json", "{\"engine\":\"piper\",\"voice\":\"en_GB-alan-medium\"}");
        write(dir / "tts_google.json.off", "{\"engine\":\"google\"}");
        write(dir / "gemini_key.txt", "  FILEKEY  \nsecond line\n");
        write(dir / "settings.json", "{\"ai_backend\":\"gemini\",\"old_key\":1}");
        auto done = profile_settings::import_old_files(dir);
        check(done.size() == 3, "three old files imported (info, piper, key)");
        json data = profile_settings::load(dir);
        check(data["info"]["home_location"] == "Eunice" && data["tts"]["piper"]["voice"] == "en_GB-alan-medium", "their content is in the right sections");
        check(data["keys"]["gemini"] == "FILEKEY", "key: first line, trimmed");
        check(!data["tts"].contains("google"), "a file renamed .off is not imported");
        check(data["ai_backend"] == "gemini" && data["old_key"] == 1, "existing settings untouched");
        check(fs::exists(dir / "info_settings.json") && fs::exists(dir / "tts_piper.json") && fs::exists(dir / "gemini_key.txt"), "old files are left in place");
        check(profile_settings::import_old_files(dir).empty(), "a second run imports nothing");
        write(dir / "info_settings.json", "{\"home_location\":\"Elsewhere\"}");
        write(dir / "gemini_key.txt", "NEWKEY");
        check(profile_settings::import_old_files(dir).empty() && profile_settings::load(dir)["info"]["home_location"] == "Eunice" && profile_settings::gemini_key(dir) == "FILEKEY", "once a section exists it wins over the old file");
    }
    {
        fs::path dir = fresh();
        write(dir / "info_settings.json", "not json");
        write(dir / "gemini_key.txt", "\n\n");
        check(profile_settings::import_old_files(dir).empty() && !fs::exists(dir / "settings.json"), "unreadable old file and an empty key: nothing imported, no file made");
        write(dir / "tts_piper.json", "{\"engine\":\"piper\"}");
        check(profile_settings::import_old_files(dir).size() == 1 && fs::exists(dir / "settings.json"), "no settings.json yet: it is made from what can be imported");
        check(profile_settings::import_old_files(work / "nowhere").empty(), "a folder that does not exist: nothing");
    }

    if (failures) { std::printf("FAILED (%d failed)\n", failures); return 1; }
    std::printf("ALL PASSED (0 failed)\n");
    return 0;
}
