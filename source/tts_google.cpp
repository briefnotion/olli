#ifndef TTS_GOOGLE_CPP
#define TTS_GOOGLE_CPP

#include "tts_google.h"
#include "profile_settings.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// ---- config -------------------------------------------------------------------------------------------------------

bool GOOGLE_VOICE_CONFIG::load(const std::filesystem::path& profile_dir, GOOGLE_VOICE_CONFIG& config, std::string& problem)
{
    config = GOOGLE_VOICE_CONFIG{};
    problem.clear();
    // The "tts"/"google" section of <profile>/settings.json (profile_settings.h); an older tts_google.json is copied there once at start-up.
    json parsed = profile_settings::section(profile_dir, {"tts", "google"});
    if (parsed.is_null()) return true;              // no section: simply not enabled
    if (!parsed.is_object())
    {
        problem = "settings.json: \"tts\"/\"google\" is not a JSON object";
        return false;
    }
    auto text_of = [&](const char* key, std::string& target) { if (parsed.contains(key) && parsed[key].is_string()) target = parsed[key].get<std::string>(); };
    auto number_of = [&](const char* key, int& target, int low, int high)
    {
        if (parsed.contains(key) && parsed[key].is_number_integer()) target = std::clamp(parsed[key].get<int>(), low, high);
    };
    std::string engine;
    text_of("engine", engine);
    config.enabled = (engine == "google");
    text_of("voice", config.voice);
    text_of("model", config.model);
    text_of("style", config.style);
    text_of("base_url", config.base_url);
    number_of("timeout_seconds", config.timeout_seconds, 2, 120);
    number_of("connect_timeout_seconds", config.connect_timeout_seconds, 1, 30);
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
    while (!config.base_url.empty() && config.base_url.back() == '/') config.base_url.pop_back();
    return true;
}

// ---- the engine ---------------------------------------------------------------------------------------------------

namespace
{
    struct FETCH_CONTEXT
    {
        std::function<unsigned()> current;
        unsigned mine;
        std::string body;
    };

    size_t collect_body(char* data, size_t size, size_t count, void* user)
    {
        FETCH_CONTEXT* context = static_cast<FETCH_CONTEXT*>(user);
        const size_t bytes = size * count;
        if (context->body.size() + bytes > 30u * 1024u * 1024u) return 0;      // far more audio than a sentence is
        context->body.append(data, bytes);
        return bytes;
    }

    // Asked by curl a few times a second: a non-zero answer aborts the request (stop() was called).
    int abort_if_stopped(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
    {
        FETCH_CONTEXT* context = static_cast<FETCH_CONTEXT*>(user);
        return context->current() != context->mine ? 1 : 0;
    }

    std::once_flag curl_started;
}

bool GoogleSpeech::wanted(const std::filesystem::path& profile_dir)
{
    GOOGLE_VOICE_CONFIG config;
    std::string problem;
    if (!GOOGLE_VOICE_CONFIG::load(profile_dir, config, problem)) return false;
    return config.enabled;
}

SENTENCE_SETTINGS GoogleSpeech::settings_for(const std::filesystem::path& profile_dir, const GOOGLE_VOICE_CONFIG& config)
{
    SENTENCE_SETTINGS settings;
    settings.name = "Google voice";
    settings.log_path = profile_dir / "tts_google_log.txt";
    settings.player = config.player;
    settings.flush_ms = config.flush_ms;
    settings.blocked_seconds = config.blocked_seconds;
    settings.max_chars = config.max_chars;
    return settings;
}

GoogleSpeech::GoogleSpeech(const std::filesystem::path& profile_dir, std::unique_ptr<SpeechEngine> fallback)
    : GoogleSpeech(profile_dir, [&] { GOOGLE_VOICE_CONFIG c; std::string problem; GOOGLE_VOICE_CONFIG::load(profile_dir, c, problem); return c; }(), std::move(fallback))
{
}

GoogleSpeech::GoogleSpeech(const std::filesystem::path& profile_dir, const GOOGLE_VOICE_CONFIG& config, std::unique_ptr<SpeechEngine> fallback)
    : SentenceSpeech(settings_for(profile_dir, config), std::move(fallback)), config_(config)
{
    std::call_once(curl_started, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    key_ = load_key(profile_dir);
    log_line(std::string("Google voice started: model ") + config_.model + ", voice " + config_.voice + (key_.empty() ? ", NO KEY (put it in settings.json under keys/gemini) - the backup voice will speak everything" : ", key found"));
    start_threads();
}

GoogleSpeech::~GoogleSpeech()
{
    shut_down();        // before key_ and config_ go away: the fetch thread uses them
}

std::string GoogleSpeech::load_key(const std::filesystem::path& profile_dir)
{
    std::string key = profile_settings::gemini_key(profile_dir);
    if (key.empty())
    {
        std::ifstream file(profile_dir / "gemini_key.txt");
        if (file) std::getline(file, key);
    }
    key.erase(std::remove_if(key.begin(), key.end(), [](unsigned char c) { return std::isspace(c) != 0; }), key.end());
    if (key.empty())
    {
        const char* env = std::getenv("GEMINI_API_KEY");
        if (env) key = env;
    }
    return key;
}

// Google's 429 answer carries "retryDelay": "39682s" in its details. Returns the seconds, or 0 if it is not there.
int GoogleSpeech::retry_seconds_from_answer(const std::string& answer_body)
{
    json answer = json::parse(answer_body, nullptr, false);
    if (!answer.is_object() || !answer.contains("error") || !answer["error"].is_object()) return 0;
    const json& error = answer["error"];
    if (!error.contains("details") || !error["details"].is_array()) return 0;
    for (const auto& detail : error["details"])
    {
        if (!detail.is_object() || !detail.contains("retryDelay") || !detail["retryDelay"].is_string()) continue;
        const std::string delay = detail["retryDelay"].get<std::string>();          // "39682s" or "39682.5s"
        const long seconds = std::strtol(delay.c_str(), nullptr, 10);
        if (seconds > 0) return static_cast<int>(std::min(seconds, 86400L));        // never rest longer than a day
    }
    return 0;
}

bool GoogleSpeech::fetch_audio(const std::string& text, unsigned generation, std::string& wav_path, std::string& error, int& block_seconds)
{
    if (key_.empty()) return false;          // not set up: the backup voice speaks, nothing to log (the start-up line said so)
    json request = {
        {"contents", json::array({json{{"parts", json::array({json{{"text", config_.style.empty() ? text : config_.style + " " + text}}})}}})},
        {"generationConfig", {
            {"responseModalities", json::array({"AUDIO"})},
            {"speechConfig", {{"voiceConfig", {{"prebuiltVoiceConfig", {{"voiceName", config_.voice}}}}}}}
        }}
    };
    const std::string body = request.dump();
    const std::string url = config_.base_url + "/v1beta/models/" + config_.model + ":generateContent";

    CURL* curl = curl_easy_init();
    if (!curl)
    {
        error = "could not start a request";
        return false;
    }
    FETCH_CONTEXT context{[this] { return current_generation(); }, generation, ""};
    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, ("x-goog-api-key: " + key_).c_str());      // in a header, never in the address

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &context);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(config_.timeout_seconds));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, static_cast<long>(config_.connect_timeout_seconds));
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, abort_if_stopped);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &context);

    const CURLcode result = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (result == CURLE_ABORTED_BY_CALLBACK) return false;       // stop() - not a failure, no error text
    if (result != CURLE_OK)
    {
        error = curl_easy_strerror(result);
        return false;
    }

    json answer = json::parse(context.body, nullptr, false);
    if (http_code != 200)
    {
        std::string message = "HTTP " + std::to_string(http_code);
        if (answer.is_object() && answer.contains("error") && answer["error"].is_object() && answer["error"].contains("message") && answer["error"]["message"].is_string())
            message += ": " + answer["error"]["message"].get<std::string>().substr(0, 150);
        error = message;
        if (http_code == 429)
        {
            const int wait = retry_seconds_from_answer(context.body);
            if (wait > 0) block_seconds = wait;        // the free allowance is used up: rest until Google says it is back
        }
        return false;
    }

    std::string data, mime;
    try
    {
        const json& part = answer.at("candidates").at(0).at("content").at("parts").at(0);
        const json& inline_data = part.contains("inlineData") ? part["inlineData"] : part.at("inline_data");
        data = inline_data.at("data").get<std::string>();
        mime = inline_data.value("mimeType", inline_data.value("mime_type", std::string()));
    }
    catch (const std::exception&)
    {
        error = "the answer had no audio in it";
        return false;
    }
    std::string audio;
    if (!tts_text::base64_decode(data, audio) || audio.empty())
    {
        error = "the audio in the answer could not be read";
        return false;
    }
    const std::string wav = tts_text::to_wav(audio, mime);

    return write_temp_wav(wav, wav_path, error);
}



#endif // TTS_GOOGLE_CPP
