#include "profile_settings.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace
{
    using json = profile_settings::json;

    bool read_text(const fs::path& path, std::string& text)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file) return false;
        std::stringstream buffer;
        buffer << file.rdbuf();
        text = buffer.str();
        return true;
    }

    // True if the file reads and holds a JSON object.
    bool read_object(const fs::path& path, json& out)
    {
        std::string text;
        if (!read_text(path, text)) return false;
        json parsed = json::parse(text, nullptr, false);
        if (!parsed.is_object()) return false;
        out = std::move(parsed);
        return true;
    }

    bool write_text(const fs::path& path, const std::string& text)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file << text;
        file.flush();
        return static_cast<bool>(file);
    }

    fs::path file_of(const fs::path& dir)   { return dir / "settings.json"; }
    fs::path backup_of(const fs::path& dir) { return dir / "settings.json.bak"; }

    const json* find_path(const json& root, const std::vector<const char*>& path)
    {
        const json* here = &root;
        for (const char* key : path)
        {
            if (!here->is_object()) return nullptr;
            auto it = here->find(key);
            if (it == here->end()) return nullptr;
            here = &*it;
        }
        return here;
    }

    json& make_path(json& root, const std::vector<const char*>& path)
    {
        json* here = &root;
        for (const char* key : path)
        {
            if (!here->is_object()) *here = json::object();     // something else sat here: it is replaced by the new section
            here = &(*here)[key];
        }
        return *here;
    }

    std::string trimmed(const std::string& text)
    {
        const size_t first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        const size_t last = text.find_last_not_of(" \t\r\n");
        return text.substr(first, last - first + 1);
    }
}

namespace profile_settings
{
    json load(const fs::path& profile_dir, std::string* note)
    {
        if (note) note->clear();
        json data;
        std::error_code ec;
        if (read_object(file_of(profile_dir), data)) return data;

        const bool main_exists = fs::exists(file_of(profile_dir), ec);
        if (!main_exists && !fs::exists(backup_of(profile_dir), ec)) return json::object();     // a new profile

        if (read_object(backup_of(profile_dir), data))
        {
            if (note) *note = main_exists ? "settings.json could not be read - using settings.json.bak" : "settings.json is missing - using settings.json.bak";
            return data;
        }
        if (note) *note = main_exists ? "settings.json could not be read and there is no usable settings.json.bak - starting with empty settings" : "";
        return json::object();
    }

    bool save(const fs::path& profile_dir, const json& data, std::string* problem)
    {
        if (problem) problem->clear();
        auto fail = [&](const std::string& why) { if (problem) *problem = why; return false; };
        if (!data.is_object()) return fail("settings must be a JSON object");

        std::error_code ec;
        fs::create_directories(profile_dir, ec);

        // Keep what is there now: a good file becomes the backup, one that cannot be read is kept as .damaged.
        json current;
        if (fs::exists(file_of(profile_dir), ec))
        {
            if (read_object(file_of(profile_dir), current))
            {
                const fs::path temp = backup_of(profile_dir).string() + ".tmp";
                std::string text;
                if (read_text(file_of(profile_dir), text) && write_text(temp, text))
                {
                    chmod(temp.c_str(), S_IRUSR | S_IWUSR);
                    fs::rename(temp, backup_of(profile_dir), ec);
                    if (ec) fs::remove(temp, ec);
                }
            }
            else
            {
                fs::copy_file(file_of(profile_dir), profile_dir / "settings.json.damaged", fs::copy_options::overwrite_existing, ec);
            }
        }

        const fs::path temp = file_of(profile_dir).string() + ".tmp";
        if (!write_text(temp, data.dump(4) + "\n")) { fs::remove(temp, ec); return fail("could not write " + temp.string()); }
        chmod(temp.c_str(), S_IRUSR | S_IWUSR);
        fs::rename(temp, file_of(profile_dir), ec);
        if (ec) { fs::remove(temp, ec); return fail("could not replace settings.json: " + ec.message()); }
        return true;
    }

    json section(const fs::path& profile_dir, std::initializer_list<const char*> path)
    {
        const json data = load(profile_dir);
        const json* found = find_path(data, std::vector<const char*>(path));
        return found ? *found : json();
    }

    bool set_section(const fs::path& profile_dir, std::initializer_list<const char*> path, const json& value, std::string* problem)
    {
        json data = load(profile_dir);
        make_path(data, std::vector<const char*>(path)) = value;
        return save(profile_dir, data, problem);
    }

    std::string gemini_key(const fs::path& profile_dir)
    {
        const json value = section(profile_dir, {"keys", "gemini"});
        return value.is_string() ? trimmed(value.get<std::string>()) : std::string();
    }

    std::vector<std::string> import_old_files(const fs::path& profile_dir)
    {
        std::vector<std::string> done;
        std::error_code ec;
        if (profile_dir.empty() || !fs::exists(profile_dir, ec)) return done;

        json data = load(profile_dir);
        bool changed = false;

        struct OLD_FILE { const char* name; std::vector<const char*> path; const char* label; };
        const OLD_FILE json_files[] = {
            {"info_settings.json", {"info"},         "info"},
            {"tts_piper.json",     {"tts", "piper"},  "tts/piper"},
            {"tts_google.json",    {"tts", "google"}, "tts/google"},
        };
        for (const OLD_FILE& old : json_files)
        {
            const json* there = find_path(data, old.path);
            if (there && !there->is_null()) continue;                       // the new section already exists: it wins
            json content;
            if (!read_object(profile_dir / old.name, content)) continue;    // no file, or one that cannot be read
            make_path(data, old.path) = content;
            done.push_back(std::string(old.name) + " -> " + old.label);
            changed = true;
        }

        const json* key = find_path(data, {"keys", "gemini"});
        if (!key || key->is_null())
        {
            std::string text;
            if (read_text(profile_dir / "gemini_key.txt", text))
            {
                const size_t newline = text.find('\n');
                const std::string first_line = trimmed(newline == std::string::npos ? text : text.substr(0, newline));
                if (!first_line.empty())
                {
                    make_path(data, {"keys", "gemini"}) = first_line;
                    done.push_back("gemini_key.txt -> keys/gemini");
                    changed = true;
                }
            }
        }

        if (changed && !save(profile_dir, data)) done.clear();
        return done;
    }
}
