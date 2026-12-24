#ifndef TTS_SENTENCES_CPP
#define TTS_SENTENCES_CPP

#include "tts_sentences.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <fstream>

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

// ---- text helpers ------------------------------------------------------------------------------------------------

namespace tts_text
{
    std::string ssml_to_plain(const std::string& text)
    {
        // 1. Tags out. Only <break .../> separates words; the others (<prosody>, <emphasis>) sit around words.
        std::string without_tags;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != '<')
            {
                without_tags += text[i];
                continue;
            }
            size_t close = text.find('>', i);
            if (close == std::string::npos)
            {
                without_tags += text.substr(i);      // a stray "<" with no end: keep it as it is
                break;
            }
            if (text.compare(i + 1, 5, "break") == 0) without_tags += ' ';
            i = close;
        }

        // 2. Entities decoded, after the tags are gone so "&lt;b&gt;" stays text.
        std::string decoded;
        for (size_t i = 0; i < without_tags.size(); ++i)
        {
            if (without_tags[i] == '&')
            {
                static const std::pair<const char*, char> entities[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
                bool replaced = false;
                for (const auto& entity : entities)
                {
                    const std::string name = entity.first;
                    if (without_tags.compare(i, name.size(), name) == 0)
                    {
                        decoded += entity.second;
                        i += name.size() - 1;
                        replaced = true;
                        break;
                    }
                }
                if (replaced) continue;
            }
            decoded += without_tags[i];
        }

        // 3. Runs of whitespace become one space. One leading or trailing space is kept: text arrives in pieces and a
        //    piece may start or end between words.
        std::string out;
        bool in_space = false;
        for (char c : decoded)
        {
            if (std::isspace(static_cast<unsigned char>(c)))
            {
                if (!in_space) out += ' ';
                in_space = true;
            }
            else
            {
                out += c;
                in_space = false;
            }
        }
        return out;
    }

    std::string escape_ssml(const std::string& text)
    {
        std::string out;
        for (char c : text)
        {
            if (c == '&') out += "&amp;";
            else if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else out += c;
        }
        return out;
    }

    static std::string trimmed(const std::string& text)
    {
        size_t first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        size_t last = text.find_last_not_of(" \t\r\n");
        return text.substr(first, last - first + 1);
    }

    std::string take_sentences(std::string& text, size_t max_chars, bool flush)
    {
        const size_t n = text.size();
        size_t last_end = 0;                 // just after the last complete sentence that fits
        for (size_t i = 0; i < n; ++i)
        {
            const char c = text[i];
            bool boundary = (c == '\n');
            if (c == '.' || c == '!' || c == '?')
            {
                if (i + 1 < n) boundary = std::isspace(static_cast<unsigned char>(text[i + 1])) != 0;
                else boundary = flush;       // a full stop at the very end may be "3." of "3.5"
            }
            if (!boundary) continue;
            if (i + 1 > max_chars) break;
            last_end = i + 1;
        }

        size_t take = 0;
        if (flush && n <= max_chars) take = n;
        else if (last_end > 0) take = last_end;
        else if (n > max_chars)
        {
            // One long sentence: cut at the last space before the limit.
            size_t space = text.rfind(' ', max_chars);
            take = (space == std::string::npos || space == 0) ? max_chars : space;
        }
        else if (flush) take = n;

        if (take == 0) return "";
        std::string out = trimmed(text.substr(0, take));
        text.erase(0, take);
        size_t keep = text.find_first_not_of(" \t\r\n");
        text.erase(0, keep == std::string::npos ? text.size() : keep);
        return out;
    }

    bool base64_decode(const std::string& encoded, std::string& out)
    {
        out.clear();
        unsigned buffer = 0;
        int bits = 0;
        size_t padding = 0;
        for (char c : encoded)
        {
            if (c == '\n' || c == '\r' || c == ' ') continue;
            if (c == '=') { ++padding; continue; }
            if (padding > 0) return false;           // data after the padding
            int value;
            if (c >= 'A' && c <= 'Z') value = c - 'A';
            else if (c >= 'a' && c <= 'z') value = c - 'a' + 26;
            else if (c >= '0' && c <= '9') value = c - '0' + 52;
            else if (c == '+') value = 62;
            else if (c == '/') value = 63;
            else return false;
            buffer = (buffer << 6) | static_cast<unsigned>(value);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                out += static_cast<char>((buffer >> bits) & 0xFF);
            }
        }
        return padding <= 2;
    }

    static void put_u32(std::string& out, unsigned value) { for (int i = 0; i < 4; ++i) out += static_cast<char>((value >> (8 * i)) & 0xFF); }
    static void put_u16(std::string& out, unsigned value) { for (int i = 0; i < 2; ++i) out += static_cast<char>((value >> (8 * i)) & 0xFF); }

    std::string to_wav(const std::string& audio, const std::string& mime_type)
    {
        if (audio.size() >= 12 && audio.compare(0, 4, "RIFF") == 0 && audio.compare(8, 4, "WAVE") == 0) return audio;

        unsigned rate = 24000;
        size_t at = mime_type.find("rate=");
        if (at != std::string::npos)
        {
            unsigned parsed = static_cast<unsigned>(std::strtoul(mime_type.c_str() + at + 5, nullptr, 10));
            if (parsed >= 8000 && parsed <= 96000) rate = parsed;
        }
        const unsigned data_size = static_cast<unsigned>(audio.size());
        std::string wav = "RIFF";
        put_u32(wav, 36 + data_size);
        wav += "WAVEfmt ";
        put_u32(wav, 16);
        put_u16(wav, 1);               // PCM
        put_u16(wav, 1);               // mono
        put_u32(wav, rate);
        put_u32(wav, rate * 2);        // bytes per second
        put_u16(wav, 2);               // bytes per sample
        put_u16(wav, 16);              // bits
        wav += "data";
        put_u32(wav, data_size);
        wav += audio;
        return wav;
    }
}


// ---- the sentence-by-sentence engine --------------------------------------------------------------------------------

SentenceSpeech::SentenceSpeech(const SENTENCE_SETTINGS& settings, std::unique_ptr<SpeechEngine> fallback)
    : settings_(settings), fallback_(std::move(fallback))
{
    last_append_ = Clock::now();
    blocked_until_ = Clock::now();
}

void SentenceSpeech::start_threads()
{
    if (fetch_thread_.joinable()) return;
    fetch_thread_ = std::thread([this] { fetch_loop(); });
    play_thread_ = std::thread([this] { play_loop(); });
}

void SentenceSpeech::shut_down()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        shutting_down_ = true;
    }
    stop();
    cv_.notify_all();
    if (fetch_thread_.joinable()) fetch_thread_.join();
    if (play_thread_.joinable()) play_thread_.join();
}

SentenceSpeech::~SentenceSpeech()
{
    shut_down();
}

unsigned SentenceSpeech::current_generation() const
{
    return generation_.load();
}

bool SentenceSpeech::make_temp_wav(std::string& path, std::string& error)
{
    std::string path_template = (std::filesystem::temp_directory_path() / "tts_XXXXXX.wav").string();
    int fd = mkstemps(path_template.data(), 4);
    if (fd < 0)
    {
        error = "could not make a temporary file";
        return false;
    }
    close(fd);
    path = path_template;
    return true;
}

bool SentenceSpeech::write_temp_wav(const std::string& wav, std::string& path, std::string& error)
{
    if (!make_temp_wav(path, error)) return false;
    std::ofstream file(path, std::ios::binary);
    file.write(wav.data(), static_cast<std::streamsize>(wav.size()));
    file.close();
    if (!file)
    {
        error = "could not write the audio file";
        std::error_code ec;
        std::filesystem::remove(path, ec);
        path.clear();
        return false;
    }
    return true;
}

void SentenceSpeech::log_line(const std::string& line)
{
    std::lock_guard<std::mutex> lock(log_mutex_);
    char stamp[32];
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
    std::ofstream file(settings_.log_path, std::ios::app);
    file << stamp << "  " << line << "\n";
}

void SentenceSpeech::speakAsync(const std::string& text)
{
    std::string plain = tts_text::ssml_to_plain(text);
    if (plain.find_first_not_of(' ') == std::string::npos) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_ += plain;
        last_append_ = Clock::now();
    }
    cv_.notify_all();
}

void SentenceSpeech::stop()
{
    std::vector<std::string> files;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++generation_;
        pending_.clear();
        for (const auto& item : items_) if (!item->wav_path.empty()) files.push_back(item->wav_path);
        items_.clear();
    }
    cv_.notify_all();
    int pid = player_pid_.load();
    if (pid > 0) kill(pid, SIGTERM);
    if (fallback_) fallback_->stop();
    std::error_code ec;
    for (const auto& file : files) std::filesystem::remove(file, ec);
}

bool SentenceSpeech::isSpeaking() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !pending_.empty() || !items_.empty() || playing_.load();     // text not yet cut into sentences counts too
}

size_t SentenceSpeech::backlog_chars() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    size_t total = pending_.size();
    for (const auto& item : items_) if (item->state == 0 || item->state == 1) total += item->text.size();
    return total;
}

// Cuts sentences off the buffer into items, and fetches the audio for the oldest item that has none yet.
void SentenceSpeech::fetch_loop()
{
    std::unique_lock<std::mutex> lock(mutex_);
    while (!shutting_down_)
    {
        cv_.wait_for(lock, std::chrono::milliseconds(50));
        if (shutting_down_) break;

        const bool flush = !pending_.empty() && Clock::now() - last_append_ >= std::chrono::milliseconds(settings_.flush_ms);
        for (;;)
        {
            std::string sentence = tts_text::take_sentences(pending_, settings_.max_chars, flush);
            if (sentence.empty()) break;
            auto item = std::make_shared<ITEM>();
            item->text = sentence;
            item->generation = generation_.load();
            items_.push_back(item);
        }

        std::shared_ptr<ITEM> next;
        for (const auto& item : items_) if (item->state == 0) { next = item; break; }
        if (!next) continue;

        next->state = 1;
        const unsigned generation = next->generation;
        const std::string text = next->text;
        const bool try_engine = Clock::now() >= blocked_until_;
        lock.unlock();

        std::string wav_path, error;
        int block_seconds = settings_.blocked_seconds;
        const bool ok = try_engine && fetch_audio(text, generation, wav_path, error, block_seconds);

        lock.lock();
        if (try_engine && !ok && !error.empty())
        {
            blocked_until_ = Clock::now() + std::chrono::seconds(block_seconds);
            log_line(settings_.name + " failed: " + error + " - the backup voice for the next " + std::to_string(block_seconds) + " s");
        }
        if (generation != generation_.load())
        {
            std::error_code ec;
            if (!wav_path.empty()) std::filesystem::remove(wav_path, ec);      // stop() came while it was being fetched
            continue;
        }
        next->wav_path = wav_path;
        next->state = ok ? 2 : 3;
        cv_.notify_all();
    }
}

// Plays the finished items in order, one at a time.
void SentenceSpeech::play_loop()
{
    std::unique_lock<std::mutex> lock(mutex_);
    while (!shutting_down_)
    {
        cv_.wait(lock, [this] { return shutting_down_ || (!items_.empty() && items_.front()->state >= 2); });
        if (shutting_down_) break;

        std::shared_ptr<ITEM> item = items_.front();
        items_.pop_front();
        playing_ = true;       // set under the lock, so isSpeaking() never sees a gap between "queued" and "playing"
        const unsigned generation = item->generation;
        lock.unlock();

        if (generation == generation_.load())
        {
            if (item->state == 2)
            {
                if (!play_file(item->wav_path)) log_line("the audio player failed on a Google voice file");
            }
            else
            {
                speak_with_fallback(item->text, generation);
            }
        }
        std::error_code ec;
        if (!item->wav_path.empty()) std::filesystem::remove(item->wav_path, ec);

        lock.lock();
        playing_ = false;
        cv_.notify_all();
    }
}

bool SentenceSpeech::play_file(const std::string& wav_path)
{
    std::vector<std::string> arguments = settings_.player;
    arguments.push_back(wav_path);
    std::vector<char*> argv;
    for (auto& argument : arguments) argv.push_back(argument.data());
    argv.push_back(nullptr);

    const unsigned generation = generation_.load();
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0)
    {
        int null = open("/dev/null", O_WRONLY);
        if (null >= 0) { dup2(null, STDOUT_FILENO); dup2(null, STDERR_FILENO); }
        execvp(argv[0], argv.data());
        _exit(127);
    }
    player_pid_ = pid;
    if (generation != generation_.load()) kill(pid, SIGTERM);       // stop() came between the check and the fork
    int status = 0;
    waitpid(pid, &status, 0);
    player_pid_ = -1;
    return generation != generation_.load() || (WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

void SentenceSpeech::speak_with_fallback(const std::string& text, unsigned generation)
{
    if (!fallback_) return;
    fallback_->speakAsync(tts_text::escape_ssml(text));
    // The backup starts on its own thread: give it a moment to begin before asking whether it has finished.
    for (int i = 0; i < 40 && !fallback_->isSpeaking() && generation == generation_.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    while (fallback_->isSpeaking() && generation == generation_.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
}


#endif // TTS_SENTENCES_CPP
