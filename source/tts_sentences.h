#ifndef TTS_SENTENCES_H
#define TTS_SENTENCES_H

// The shared machinery of the voices that make a sound file for each sentence (the Google voice, tts_google.h, and the
// Piper voice, tts_piper.h). The engine-specific part is one function, fetch_audio(): given a sentence, make a WAV file.
// Everything else is here:
//
//   speakAsync() appends text to a buffer; a fetch thread cuts complete sentences off it (a trailing piece with no full
//   stop waits for more, or is let go after flush_ms of quiet) and calls fetch_audio() for each in turn; a play thread
//   plays the finished files in order. The next sentence is made while the current one plays, so only the first one has
//   a visible delay. If fetch_audio() fails, that sentence is spoken by the backup voice instead, and after a failure the
//   engine is not tried again for blocked_seconds (the engine may ask for a longer wait), so a lost connection or a used-up
//   quota costs one wait, not one per sentence. Failures are written to the engine's own log file, never to the screen.
//
// A derived class calls start_threads() at the end of its constructor and shut_down() at the start of its destructor.
//
// The pure text helpers are in namespace tts_text and are tested on their own (source/tests/tts_google_test.cpp).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "speech_engine.h"

namespace tts_text
{
    // SSML text -> plain text: tags removed, the five XML entities decoded, whitespace collapsed to single spaces.
    std::string ssml_to_plain(const std::string& text);

    // Plain text -> safe to send to espeak-ng's SSML input (& < > escaped).
    std::string escape_ssml(const std::string& text);

    // Takes complete sentences off the front of `text` (erasing them from it), at most max_chars of them, and returns them.
    // A sentence ends at . ! ? followed by whitespace, or at a newline. A full stop at the very end of the text is not yet
    // known to be an end ("3." may be "3.5"), so it is only taken when `flush` is true; flush also takes whatever is left.
    // If a single sentence is longer than max_chars it is cut at the last space before the limit. Returns "" when there is
    // nothing to take yet.
    std::string take_sentences(std::string& text, size_t max_chars, bool flush);

    // Standard base64 -> bytes. Returns false for anything that is not valid base64.
    bool base64_decode(const std::string& encoded, std::string& out);

    // Raw 16-bit mono PCM (the sample rate is in a mime type like "...;rate=24000") or a WAV file in, a playable WAV out.
    std::string to_wav(const std::string& audio, const std::string& mime_type);
}

struct SENTENCE_SETTINGS
{
    std::string name = "voice";                // used in the log ("Google voice failed: ...")
    std::filesystem::path log_path;
    std::vector<std::string> player = {"aplay", "-q"};   // the audio file is added as the last argument
    int flush_ms = 1200;                       // a piece of text with no full stop is spoken anyway after this much quiet
    int blocked_seconds = 60;                  // after a failure, do not try the engine again for this long
    size_t max_chars = 350;                    // most text handed to fetch_audio() at once
};

class SentenceSpeech : public SpeechEngine
{
    public:
        ~SentenceSpeech() override;

        SentenceSpeech(const SentenceSpeech&) = delete;
        SentenceSpeech& operator=(const SentenceSpeech&) = delete;

        void speakAsync(const std::string& text) override;
        void stop() override;
        bool isSpeaking() const override;

    protected:
        // `fallback` speaks anything the engine cannot (it may be null: then that text is simply not spoken).
        SentenceSpeech(const SENTENCE_SETTINGS& settings, std::unique_ptr<SpeechEngine> fallback);

        void start_threads();
        void shut_down();

        // Makes a WAV file for `text` (plain text) and puts its path in wav_path. Runs on the fetch thread. Return false
        // with an empty `error` when the engine simply cannot be used right now (not set up) or stop() cancelled it - the
        // sentence goes to the backup voice and nothing is logged. Return false with an `error` for a real failure: it is
        // logged and the engine rests for block_seconds (set it to change the default).
        // Check current_generation() == generation now and then during a long wait, and give up if it is false (stop() was called).
        virtual bool fetch_audio(const std::string& text, unsigned generation, std::string& wav_path, std::string& error, int& block_seconds) = 0;

        unsigned current_generation() const;
        void log_line(const std::string& line);

        // How many characters of text are still waiting to be turned into audio: text not yet cut into sentences plus
        // sentences not yet made (the one being made counts). Safe to call from fetch_audio().
        size_t backlog_chars() const;

        // A new empty file in the temp folder, ending .wav.
        static bool make_temp_wav(std::string& path, std::string& error);
        static bool write_temp_wav(const std::string& wav, std::string& path, std::string& error);

    private:
        struct ITEM
        {
            std::string text;                  // plain text
            unsigned generation = 0;           // stop() makes older items worthless
            int state = 0;                     // 0 waiting to be made, 1 being made, 2 audio ready, 3 failed (use the backup)
            std::string wav_path;
        };
        using Clock = std::chrono::steady_clock;

        void fetch_loop();
        void play_loop();
        bool play_file(const std::string& wav_path);
        void speak_with_fallback(const std::string& text, unsigned generation);

        SENTENCE_SETTINGS settings_;
        std::unique_ptr<SpeechEngine> fallback_;

        mutable std::mutex mutex_;
        std::condition_variable cv_;
        std::string pending_;                  // text that has arrived but is not yet cut into sentences
        Clock::time_point last_append_;
        std::deque<std::shared_ptr<ITEM>> items_;
        std::atomic<unsigned> generation_{0};  // read without the lock by a running request, to see whether stop() was called
        bool shutting_down_ = false;
        Clock::time_point blocked_until_;
        std::atomic<bool> playing_{false};
        std::atomic<int> player_pid_{-1};
        std::mutex log_mutex_;
        std::thread fetch_thread_;
        std::thread play_thread_;
};

#endif // TTS_SENTENCES_H
