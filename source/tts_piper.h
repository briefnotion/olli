#ifndef TTS_PIPER_H
#define TTS_PIPER_H

// The Piper voice: a neural text-to-speech that runs on this computer (CPU, no network, no limits). Each sentence is
// turned into a WAV file by running Piper (python -m piper) and played with aplay; the backup voice (espeak-ng) speaks
// anything Piper cannot. The sentence-by-sentence machinery is in tts_sentences.h; this file is only the Piper part.
// IO_WORKER_CLASS only ever sees a SpeechEngine (speech_engine.h).
//
// It is on when the profile's settings.json has a tts/piper section saying "engine": "piper" (profile_settings.h). Piper itself lives in one folder
// (default <shared olli folder>/models/piper, i.e. ~/olli_files/models/piper - "models" is the one folder new profiles do
// not copy): venv/ holds Python with the piper-tts package, voices/ holds <voice>.onnx and <voice>.onnx.json. The script
// build/install_piper.sh makes that folder. Each sentence starts Piper afresh (about 1-2 s on this machine, most of it
// loading the voice), and the next sentence is made while the current one plays.
//
// Piper takes plain text: the SSML pauses and emphasis tts_filter() makes for espeak-ng are removed for it.

#include <filesystem>
#include <memory>
#include <string>

#include "tts_sentences.h"

struct PIPER_VOICE_CONFIG
{
    bool enabled = false;                      // "engine": "piper"
    std::string voice = "en_GB-alan-medium";   // file name (without .onnx) in <piper_dir>/voices
    std::string piper_dir;                     // empty = <shared>/models/piper
    double length_scale = 1.0;                 // above 1 = slower speech, below = faster (0.5 - 2)
    double fast_length_scale = 0.0;            // 0 = off. Otherwise the speed used when a lot of text is waiting (0.75 - 2)
    int fast_at_chars = 600;                   // waiting text at which the fast speed is fully used (100 - 5000)
    std::vector<std::string> player = {"aplay", "-q"};
    int timeout_seconds = 30;                  // for one sentence
    int flush_ms = 1200;
    int blocked_seconds = 60;                  // rest after a failure
    size_t max_chars = 350;

    // Reads the tts/piper section of <profile>/settings.json. No section = disabled, not a problem. A file that cannot be read sets `problem`.
    static bool load(const std::filesystem::path& profile_dir, PIPER_VOICE_CONFIG& config, std::string& problem);
};

class PiperSpeech : public SentenceSpeech
{
    public:
        // True if settings.json has a tts/piper section that reads and says "engine": "piper".
        static bool wanted(const std::filesystem::path& profile_dir);

        // shared_dir is the shared olli folder (~/olli_files); Piper is looked for in <shared_dir>/models/piper unless the
        // config names another folder.
        PiperSpeech(const std::filesystem::path& profile_dir, const std::filesystem::path& shared_dir, std::unique_ptr<SpeechEngine> fallback);
        PiperSpeech(const std::filesystem::path& profile_dir, const std::filesystem::path& shared_dir, const PIPER_VOICE_CONFIG& config, std::unique_ptr<SpeechEngine> fallback);
        ~PiperSpeech() override;

    protected:
        bool fetch_audio(const std::string& text, unsigned generation, std::string& wav_path, std::string& error, int& block_seconds) override;

    private:
        static SENTENCE_SETTINGS settings_for(const std::filesystem::path& profile_dir, const PIPER_VOICE_CONFIG& config);
        static PIPER_VOICE_CONFIG load_config(const std::filesystem::path& profile_dir);

        PIPER_VOICE_CONFIG config_;
        std::filesystem::path python_;         // <piper_dir>/venv/bin/python
        std::filesystem::path model_;          // <piper_dir>/voices/<voice>.onnx
        bool installed_ = false;
};

#endif // TTS_PIPER_H
