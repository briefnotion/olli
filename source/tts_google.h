#ifndef TTS_GOOGLE_H
#define TTS_GOOGLE_H

// The Google voice: sends each sentence to Gemini's text-to-speech and plays the answer, with a backup voice behind it.
// The sentence-by-sentence machinery is in tts_sentences.h; this file is only the Google part - the settings and the
// request. IO_WORKER_CLASS only ever sees a SpeechEngine (speech_engine.h). It reads two things from the profile's settings.json:
// the tts/google section (turns it on and sets the voice) and keys/gemini (else gemini_key.txt, else $GEMINI_API_KEY), the
// same key the Gemini chat uses. With no tts/google section olli keeps using the other voice and nothing in this file runs.
//
// The free tier of Gemini's text-to-speech models is small (10 requests a day per project per model, seen 2026-12-23).
// When Google answers HTTP 429 the engine rests until the time Google names (up to 24 hours), speaking with the backup
// voice meanwhile, instead of trying again every minute and wasting requests.

#include <filesystem>
#include <memory>
#include <string>

#include "tts_sentences.h"

struct GOOGLE_VOICE_CONFIG
{
    bool enabled = false;                      // "engine": "google"
    std::string voice = "Charon";              // one of Gemini's prebuilt voices
    std::string model = "gemini-3.8-flash-tts";
    std::string style;                         // empty = plain text only. If set it goes in front of every sentence - and Gemini
                                               // reads it aloud (found by test), so leave it empty unless you want that
    std::string base_url = "https://generativelanguage.googleapis.com";
    std::vector<std::string> player = {"aplay", "-q"};
    int timeout_seconds = 20;                  // for one request
    int connect_timeout_seconds = 5;
    int flush_ms = 1200;
    int blocked_seconds = 60;                  // rest after an ordinary failure
    size_t max_chars = 350;

    // Reads the tts/google section of <profile>/settings.json. No section = disabled, not a problem. A file that cannot be read sets `problem`.
    static bool load(const std::filesystem::path& profile_dir, GOOGLE_VOICE_CONFIG& config, std::string& problem);
};

class GoogleSpeech : public SentenceSpeech
{
    public:
        // True if settings.json has a tts/google section that reads and says "engine": "google".
        static bool wanted(const std::filesystem::path& profile_dir);

        GoogleSpeech(const std::filesystem::path& profile_dir, std::unique_ptr<SpeechEngine> fallback);
        GoogleSpeech(const std::filesystem::path& profile_dir, const GOOGLE_VOICE_CONFIG& config, std::unique_ptr<SpeechEngine> fallback);
        ~GoogleSpeech() override;

        // A 429 answer's "retry in N s" -> N, or 0 if there is none. Public so it can be tested.
        static int retry_seconds_from_answer(const std::string& answer_body);

    protected:
        bool fetch_audio(const std::string& text, unsigned generation, std::string& wav_path, std::string& error, int& block_seconds) override;

    private:
        static SENTENCE_SETTINGS settings_for(const std::filesystem::path& profile_dir, const GOOGLE_VOICE_CONFIG& config);
        void begin();
        static std::string load_key(const std::filesystem::path& profile_dir);

        GOOGLE_VOICE_CONFIG config_;
        std::string key_;
};

#endif // TTS_GOOGLE_H
