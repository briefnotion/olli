#ifndef SPEECH_ENGINE_H
#define SPEECH_ENGINE_H

// What IO_WORKER_CLASS needs from a text-to-speech engine - nothing more. Two engines implement it: the local
// espeak-ng voice (TextToSpeech, io_worker.h) and the Google voice (GoogleSpeech, tts_google.h). IO_WORKER_CLASS holds
// one through a pointer and does not know which.
//
// Text is handed over in the same form for every engine: what tts_filter() produces (markdown stripped, a few SSML tags
// for pauses and emphasis). An engine that cannot use the tags removes them itself.

#include <string>

class SpeechEngine
{
    public:
        virtual ~SpeechEngine() = default;

        // Queues text to be spoken and returns at once. Does not interrupt speech in progress.
        virtual void speakAsync(const std::string& text) = 0;

        // Interrupts speech in progress and drops everything queued.
        virtual void stop() = 0;

        // True while anything is queued, being prepared or being played. io_worker uses it both to decide when to hand over
        // the next piece of text and to keep the microphone from hearing the voice.
        virtual bool isSpeaking() const = 0;
};

#endif // SPEECH_ENGINE_H
