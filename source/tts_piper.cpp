#ifndef TTS_PIPER_CPP
#define TTS_PIPER_CPP

#include "tts_piper.h"
#include "profile_settings.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <thread>

#include <nlohmann/json.hpp>

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

using json = nlohmann::json;

bool PIPER_VOICE_CONFIG::load(const std::filesystem::path& profile_dir, PIPER_VOICE_CONFIG& config, std::string& problem)
{
    config = PIPER_VOICE_CONFIG{};
    problem.clear();
    // The "tts"/"piper" section of <profile>/settings.json (profile_settings.h); an older tts_piper.json is copied there once at start-up.
    json parsed = profile_settings::section(profile_dir, {"tts", "piper"});
    if (parsed.is_null()) return true;              // no section: simply not enabled
    if (!parsed.is_object())
    {
        problem = "settings.json: \"tts\"/\"piper\" is not a JSON object";
        return false;
    }
    auto text_of = [&](const char* key, std::string& target) { if (parsed.contains(key) && parsed[key].is_string()) target = parsed[key].get<std::string>(); };
    auto number_of = [&](const char* key, int& target, int low, int high)
    {
        if (parsed.contains(key) && parsed[key].is_number_integer()) target = std::clamp(parsed[key].get<int>(), low, high);
    };
    std::string engine;
    text_of("engine", engine);
    config.enabled = (engine == "piper");
    text_of("voice", config.voice);
    text_of("piper_dir", config.piper_dir);
    if (parsed.contains("length_scale") && parsed["length_scale"].is_number()) config.length_scale = std::clamp(parsed["length_scale"].get<double>(), 0.5, 2.0);
    if (parsed.contains("fast_length_scale") && parsed["fast_length_scale"].is_number()) config.fast_length_scale = std::clamp(parsed["fast_length_scale"].get<double>(), 0.75, 2.0);
    number_of("fast_at_chars", config.fast_at_chars, 100, 5000);
    number_of("timeout_seconds", config.timeout_seconds, 3, 300);
    number_of("flush_ms", config.flush_ms, 200, 10000);
    number_of("blocked_seconds", config.blocked_seconds, 0, 3600);
    int max_chars = static_cast<int>(config.max_chars);
    number_of("max_chars", max_chars, 80, 800);
    config.max_chars = static_cast<size_t>(max_chars);
    if (parsed.contains("player") && parsed["player"].is_array() && !parsed["player"].empty())
    {
        std::vector<std::string> player;
        for (const auto& part : parsed["player"]) if (part.is_string()) player.push_back(part.get<std::string>());
        if (!player.empty()) config.player = player;
    }
    // The voice is a file name inside <piper_dir>/voices - never a path that could point somewhere else.
    if (config.voice.empty() || config.voice.find('/') != std::string::npos || config.voice.find("..") != std::string::npos)
    {
        problem = "settings.json tts/piper: \"voice\" must be a plain voice name like en_GB-alan-medium - using the default";
        config.voice = PIPER_VOICE_CONFIG{}.voice;
    }
    return true;
}

bool PiperSpeech::wanted(const std::filesystem::path& profile_dir)
{
    PIPER_VOICE_CONFIG config;
    std::string problem;
    if (!PIPER_VOICE_CONFIG::load(profile_dir, config, problem)) return false;
    return config.enabled;
}

PIPER_VOICE_CONFIG PiperSpeech::load_config(const std::filesystem::path& profile_dir)
{
    PIPER_VOICE_CONFIG config;
    std::string problem;
    PIPER_VOICE_CONFIG::load(profile_dir, config, problem);
    return config;
}

SENTENCE_SETTINGS PiperSpeech::settings_for(const std::filesystem::path& profile_dir, const PIPER_VOICE_CONFIG& config)
{
    SENTENCE_SETTINGS settings;
    settings.name = "Piper voice";
    settings.log_path = profile_dir / "tts_piper_log.txt";
    settings.player = config.player;
    settings.flush_ms = config.flush_ms;
    settings.blocked_seconds = config.blocked_seconds;
    settings.max_chars = config.max_chars;
    return settings;
}

PiperSpeech::PiperSpeech(const std::filesystem::path& profile_dir, const std::filesystem::path& shared_dir, std::unique_ptr<SpeechEngine> fallback)
    : PiperSpeech(profile_dir, shared_dir, load_config(profile_dir), std::move(fallback))
{
}

PiperSpeech::PiperSpeech(const std::filesystem::path& profile_dir, const std::filesystem::path& shared_dir, const PIPER_VOICE_CONFIG& config, std::unique_ptr<SpeechEngine> fallback)
    : SentenceSpeech(settings_for(profile_dir, config), std::move(fallback)), config_(config)
{
    const std::filesystem::path dir = config_.piper_dir.empty() ? shared_dir / "models" / "piper" : std::filesystem::path(config_.piper_dir);
    python_ = dir / "venv" / "bin" / "python";
    model_ = dir / "voices" / (config_.voice + ".onnx");
    std::error_code ec;
    installed_ = std::filesystem::exists(python_, ec) && std::filesystem::exists(model_, ec);
    if (installed_) log_line("Piper voice started: voice " + config_.voice + " from " + dir.string());
    else log_line("Piper voice started but NOT INSTALLED: need " + python_.string() + " and " + model_.string() + " (run build/install_piper.sh) - the backup voice will speak everything");
    start_threads();
}

PiperSpeech::~PiperSpeech()
{
    shut_down();        // before the members go away: the fetch thread uses them
}

// Runs Piper on one sentence. Waits in short steps so stop() and the timeout can end it.
bool PiperSpeech::fetch_audio(const std::string& text, unsigned generation, std::string& wav_path, std::string& error, int& /*block_seconds*/)
{
    if (!installed_) return false;           // not set up: the backup voice speaks, nothing more to log (the start-up line said so)

    std::string path;
    if (!make_temp_wav(path, error)) return false;
    const std::string error_path = path + ".err";

    // Speed follows how much text is waiting: none = length_scale, fast_at_chars or more = fast_length_scale, a straight
    // line between. Decided here from the engine's own queue only - nothing outside the engine can change it.
    double length_scale = config_.length_scale;
    if (config_.fast_length_scale > 0.0)
    {
        const double share = std::min(1.0, static_cast<double>(backlog_chars()) / config_.fast_at_chars);
        length_scale += (config_.fast_length_scale - length_scale) * share;
    }

    std::vector<std::string> arguments = {python_.string(), "-m", "piper", "-m", model_.string(), "-f", path,
                                          "--length-scale", std::to_string(length_scale), "--", text};
    std::vector<char*> argv;
    for (auto& argument : arguments) argv.push_back(argument.data());
    argv.push_back(nullptr);

    auto clean_up = [&](bool keep_wav)
    {
        std::error_code ec;
        std::filesystem::remove(error_path, ec);
        if (!keep_wav) std::filesystem::remove(path, ec);
    };

    pid_t pid = fork();
    if (pid < 0)
    {
        error = "could not start Piper";
        clean_up(false);
        return false;
    }
    if (pid == 0)
    {
        int null = open("/dev/null", O_RDONLY);
        if (null >= 0) dup2(null, STDIN_FILENO);
        int out = open("/dev/null", O_WRONLY);
        if (out >= 0) dup2(out, STDOUT_FILENO);
        int err = open(error_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (err >= 0) dup2(err, STDERR_FILENO);
        execv(argv[0], argv.data());
        _exit(127);
    }

    const auto started = std::chrono::steady_clock::now();
    int status = 0;
    for (;;)
    {
        const pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) break;
        if (done < 0)
        {
            error = "lost track of the Piper process";
            clean_up(false);
            return false;
        }
        const bool timed_out = std::chrono::steady_clock::now() - started > std::chrono::seconds(config_.timeout_seconds);
        if (current_generation() != generation || timed_out)
        {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            clean_up(false);
            if (timed_out && current_generation() == generation) error = "Piper took more than " + std::to_string(config_.timeout_seconds) + " s";
            return false;                    // stop() called: no error text, nothing logged
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        std::ifstream err_file(error_path);
        std::string last, line;
        while (std::getline(err_file, line)) if (!line.empty()) last = line;
        error = "Piper failed" + (WIFEXITED(status) ? " (exit " + std::to_string(WEXITSTATUS(status)) + ")" : std::string(" (killed)")) + (last.empty() ? "" : ": " + last.substr(0, 150));
        clean_up(false);
        return false;
    }
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) <= 44 || ec)
    {
        error = "Piper made no audio";
        clean_up(false);
        return false;
    }
    clean_up(true);
    wav_path = path;
    return true;
}

#endif // TTS_PIPER_CPP
