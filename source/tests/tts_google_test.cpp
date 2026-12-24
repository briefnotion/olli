// Stand-alone test of source/tts_google.cpp (not part of the olli build). Run tests/tts_google_test.sh, which builds this
// against the real tts_google.cpp and starts tts_google_stub.py as a stand-in for Google. No real network call is made.
#include "../tts_google.h"
#include "../tts_sentences.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <thread>

using namespace tts_text;
namespace fs = std::filesystem;

static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++fails; }
static std::string slurp(const fs::path& p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }
static int count_lines(const fs::path& p) { std::ifstream f(p); std::string l; int n = 0; while (std::getline(f, l)) ++n; return n; }
static void write(const fs::path& p, const std::string& t) { std::ofstream(p) << t; }
// The Google settings live in the "tts"/"google" section of the profile's settings.json (profile_settings.h).
static void put_section(const fs::path& dir, const std::string& section_text) { write(dir / "settings.json", "{\"tts\":{\"google\":" + section_text + "}}"); }
static bool has(const std::string& t, const std::string& part) { return t.find(part) != std::string::npos; }
static void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static bool wait_until(const std::function<bool()>& done, int ms) { for (int i = 0; i < ms / 20; ++i) { if (done()) return true; pause_ms(20); } return done(); }

// The backup voice: records what it was asked to say, "speaks" for 150 ms.
class FakeBackup : public SpeechEngine
{
    public:
        std::vector<std::string> said_list() const { std::lock_guard<std::mutex> l(m); return said_; }
        size_t said_count() const { std::lock_guard<std::mutex> l(m); return said_.size(); }
        std::string said_at(size_t i) const { std::lock_guard<std::mutex> l(m); return i < said_.size() ? said_[i] : ""; }
        int stop_count() const { std::lock_guard<std::mutex> l(m); return stops_; }
        void speakAsync(const std::string& t) override { std::lock_guard<std::mutex> l(m); said_.push_back(t); until = std::chrono::steady_clock::now() + std::chrono::milliseconds(150); }
        void stop() override { std::lock_guard<std::mutex> l(m); ++stops_; until = std::chrono::steady_clock::now(); }
        bool isSpeaking() const override { std::lock_guard<std::mutex> l(m); return std::chrono::steady_clock::now() < until; }
    private:
        mutable std::mutex m;
        std::vector<std::string> said_;
        int stops_ = 0;
        std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now();
};

int main(int argc, char** argv)
{
    if (argc < 5) { std::printf("usage: tts_google_test PORT CONTROL_FILE STUB_LOG WORKDIR\n"); return 2; }
    const std::string port = argv[1];
    const fs::path control = argv[2], stub_log = argv[3], work = argv[4];

    std::printf("text helpers\n");
    check(ssml_to_plain("<prosody pitch=\"+15%\" rate=\"90%\">Hello</prosody> <emphasis level=\"moderate\">world</emphasis>") == "Hello world", "tags removed");
    check(ssml_to_plain("Heading<break time=\"500ms\"/>Next") == "Heading Next", "<break> becomes a space");
    check(ssml_to_plain("Tom &amp; Jerry &lt;3 &gt;") == "Tom & Jerry <3 >", "entities decoded");
    check(ssml_to_plain("a  \n\t b") == "a b", "whitespace collapsed");
    check(ssml_to_plain("1 < 2") == "1 < 2", "stray < kept");
    check(escape_ssml("a & b < c > d") == "a &amp; b &lt; c &gt; d", "escape_ssml");
    check(ssml_to_plain(escape_ssml("x <y> & z")) == "x <y> & z", "escape then plain round-trips");

    std::string t = "Hello there. How are you? Fine";
    check(take_sentences(t, 350, false) == "Hello there. How are you?" && t == "Fine", "complete sentences taken, tail kept");
    check(take_sentences(t, 350, false).empty() && t == "Fine", "no full stop: nothing yet");
    check(take_sentences(t, 350, true) == "Fine" && t.empty(), "flush takes the tail");
    t = "It costs 3.";
    check(take_sentences(t, 350, false).empty(), "trailing full stop waits (could be 3.5)");
    check(take_sentences(t, 350, true) == "It costs 3.", "trailing full stop taken on flush");
    t = "Pi is 3.14 roughly. Next";
    check(take_sentences(t, 350, false) == "Pi is 3.14 roughly." && t == "Next", "3.14 is not a sentence end");
    t = "Line one\nLine two\nrest";
    check(take_sentences(t, 350, false) == "Line one\nLine two" && t == "rest", "a newline ends a sentence");
    t = std::string(500, 'a') + " " + std::string(100, 'b');
    std::string cut = take_sentences(t, 350, false);
    check(cut.size() <= 350 && !cut.empty() && !t.empty(), "an over-long sentence is cut at max_chars");
    t = std::string(40, 'w') + ". " + std::string(400, 'x');
    check(take_sentences(t, 350, false) == std::string(40, 'w') + ".", "long second sentence stays for later");
    t = "";
    check(take_sentences(t, 350, true).empty(), "empty stays empty");

    std::string decoded;
    check(base64_decode("aGVsbG8=", decoded) && decoded == "hello", "base64 decode with padding");
    check(base64_decode("aGVs\nbG8=", decoded) && decoded == "hello", "base64 ignores newlines");
    check(!base64_decode("aGV$bG8=", decoded), "base64 rejects bad characters");
    check(!base64_decode("aG=Vs", decoded), "base64 rejects data after padding");

    std::string wav = to_wav(std::string(100, '\x01'), "audio/L16;codec=pcm;rate=16000");
    check(wav.size() == 144 && wav.compare(0, 4, "RIFF") == 0 && wav.compare(8, 4, "WAVE") == 0, "raw PCM gets a 44-byte WAV header");
    check(static_cast<unsigned char>(wav[24]) == 0x80 && static_cast<unsigned char>(wav[25]) == 0x3E, "rate from the mime type (16000)");
    check(to_wav(wav, "audio/wav") == wav, "a WAV is left as it is");
    check(static_cast<unsigned char>(to_wav("ab", "")[24]) == 0xC0, "no rate given: 24000");

    std::printf("config\n");
    fs::create_directories(work / "cfg");
    GOOGLE_VOICE_CONFIG cfg; std::string problem;
    check(GOOGLE_VOICE_CONFIG::load(work / "cfg", cfg, problem) && !cfg.enabled, "no file: not enabled, no problem");
    put_section(work / "cfg", "{\"engine\":\"google\",\"voice\":\"Kore\",\"flush_ms\":999999,\"base_url\":\"http://x:1/\"}");
    check(GOOGLE_VOICE_CONFIG::load(work / "cfg", cfg, problem) && cfg.enabled && cfg.voice == "Kore", "file read");
    check(cfg.flush_ms == 10000 && cfg.base_url == "http://x:1", "numbers clamped, trailing slash dropped");
    check(GoogleSpeech::wanted(work / "cfg"), "wanted() true");
    put_section(work / "cfg", "{\"engine\":\"local\"}");
    check(!GoogleSpeech::wanted(work / "cfg"), "engine local: wanted() false");
    put_section(work / "cfg", "\"not json\"");
    check(!GOOGLE_VOICE_CONFIG::load(work / "cfg", cfg, problem) && !problem.empty() && !GoogleSpeech::wanted(work / "cfg"), "a section that is not an object: problem reported, not wanted");

    std::printf("engine against the stub\n");
    const fs::path profile = work / "profile";
    fs::create_directories(profile);
    write(profile / "gemini_key.txt", "TESTKEY123\n");
    const fs::path played = work / "played.txt";
    GOOGLE_VOICE_CONFIG config;
    config.enabled = true;
    config.base_url = "http://127.0.0.1:" + port;
    config.player = {"sh", "-c", "wc -c < \"$1\" >> " + played.string(), "sh"};
    config.flush_ms = 300;
    config.timeout_seconds = 10;
    config.blocked_seconds = 2;

    auto reset = [&] { fs::remove(stub_log); fs::remove(played); write(control, "ok"); };

    { // A: normal
        reset();
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        GoogleSpeech g(profile, config, std::move(backup));
        g.speakAsync("<prosody>Hello</prosody> there. Second one here.");
        check(g.isSpeaking(), "isSpeaking true right after speakAsync's items exist or are pending");
        pause_ms(50);
        check(wait_until([&] { return fs::exists(played) && count_lines(played) == 2; }, 8000), "two sentences played");
        check(wait_until([&] { return !g.isSpeaking(); }, 2000), "isSpeaking false afterwards");
        std::string sent = slurp(stub_log);
        check(count_lines(stub_log) == 2 && has(sent, "Hello there.") && has(sent, "Second one here."), "stub got both sentences, tags gone");
        check(!has(sent, "<prosody") && !has(sent, "BADKEY"), "no tags sent, key header correct");
        check(sent.find("Hello there.") < sent.find("Second one here."), "sent in order");
        check(!has(sent, "Say") && !has(sent, "gritty"), "no style text by default (it would be read aloud)");
        check(slurp(played).find("4844") != std::string::npos, "played file = 44-byte header + 4800 bytes");
        check((b->said_count() == 0), "backup not used");
        check(!has(slurp(profile / "tts_google_log.txt"), "TESTKEY123"), "key never written to the log");
    }
    { // A2: where the key comes from - settings.json ("keys"/"gemini") first, gemini_key.txt as the older way
        const fs::path only_json = work / "profile_json_key";
        fs::create_directories(only_json);
        write(only_json / "settings.json", "{\"keys\":{\"gemini\":\"  JSONKEY456  \"}}");
        { GoogleSpeech g(only_json, config, std::make_unique<FakeBackup>()); pause_ms(100); }
        check(has(slurp(only_json / "tts_google_log.txt"), "key found"), "key in settings.json is found");
        check(!has(slurp(only_json / "tts_google_log.txt"), "JSONKEY456"), "and never written to the log");
        const fs::path both = work / "profile_both_keys";
        fs::create_directories(both);
        write(both / "settings.json", "{\"keys\":{\"gemini\":\"TESTKEY123\"}}");
        write(both / "gemini_key.txt", "WRONGKEY\n");
        reset();
        { GoogleSpeech g(both, config, std::make_unique<FakeBackup>()); g.speakAsync("One."); check(wait_until([&] { return fs::exists(stub_log); }, 8000), "request reached the stub"); }
        check(has(slurp(stub_log), "KEYOK") && !has(slurp(stub_log), "BADKEY"), "with both, the settings.json key is the one sent");
        const fs::path only_txt = work / "profile_txt_key";
        fs::create_directories(only_txt);
        write(only_txt / "gemini_key.txt", "FILEKEY789\n");
        { GoogleSpeech g(only_txt, config, std::make_unique<FakeBackup>()); pause_ms(100); }
        check(has(slurp(only_txt / "tts_google_log.txt"), "key found"), "the older gemini_key.txt still works");
    }
    { // B: error -> backup, then blocked
        reset(); fs::remove(profile / "tts_google_log.txt");
        write(control, "error500");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        GoogleSpeech g(profile, config, std::move(backup));
        g.speakAsync("First fails. Second goes straight to backup.");
        check(wait_until([&] { return b->said_count() == 2; }, 8000), "both sentences went to the backup voice");
        check(count_lines(stub_log) == 1, "Google asked once only (blocked after the failure)");
        check(b->said_count() == 2 && b->said_at(0) == "First fails." && b->said_at(1) == "Second goes straight to backup.", "backup got the plain text, in order");
        check(has(slurp(profile / "tts_google_log.txt"), "backend exploded"), "failure logged with Google's message");
        check(!fs::exists(played), "nothing played from Google");
        write(control, "ok");
        pause_ms(2300);                                   // blocked_seconds = 2
        g.speakAsync("Back to Google now.");
        check(wait_until([&] { return fs::exists(played) && count_lines(played) == 1; }, 8000), "after the block ends Google is used again");
    }
    { // B2: quota refused (429 with "retry in 3s") -> rests the 3 s Google asked for, not the usual 1 s
        reset(); write(control, "quota");
        GOOGLE_VOICE_CONFIG quick = config; quick.blocked_seconds = 1;
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        GoogleSpeech g(profile, quick, std::move(backup));
        g.speakAsync("Quota one.");
        check(wait_until([&] { return b->said_count() == 1; }, 8000), "refused sentence goes to the backup");
        check(count_lines(stub_log) == 1, "asked once");
        pause_ms(1500);                                   // longer than blocked_seconds = 1, shorter than Google's 3 s
        g.speakAsync("Quota two.");
        check(wait_until([&] { return b->said_count() == 2; }, 8000) && count_lines(stub_log) == 1, "still resting after 1.5 s: Google not asked again");
        write(control, "ok");
        pause_ms(2200);                                   // past Google's 3 s in total
        g.speakAsync("Quota three.");
        check(wait_until([&] { return fs::exists(played); }, 8000) && count_lines(stub_log) == 2, "after 3 s Google is asked again and answers");
        check(GoogleSpeech::retry_seconds_from_answer("{\"error\":{\"details\":[{\"retryDelay\":\"39682s\"}]}}") == 39682, "retryDelay parsed");
        check(GoogleSpeech::retry_seconds_from_answer("{\"error\":{\"details\":[{\"retryDelay\":\"9999999s\"}]}}") == 86400, "capped at a day");
        check(GoogleSpeech::retry_seconds_from_answer("not json") == 0 && GoogleSpeech::retry_seconds_from_answer("{}") == 0, "no delay -> 0");
    }
    { // C: text with & < > goes to the backup escaped
        reset(); write(control, "error500");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        GoogleSpeech g(profile, config, std::move(backup));
        g.speakAsync("Tom &amp; Jerry &lt;3.");
        check(wait_until([&] { return b->said_count() == 1; }, 8000) && b->said_at(0) == "Tom &amp; Jerry &lt;3.", "backup gets SSML-safe text back");
    }
    { // D: garbage answer
        reset(); write(control, "garbage");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        GoogleSpeech g(profile, config, std::move(backup));
        g.speakAsync("Garbage answer test.");
        check(wait_until([&] { return b->said_count() == 1; }, 8000), "unreadable answer -> backup");
    }
    { // E: no key
        reset();
        const fs::path nokey = work / "nokey"; fs::create_directories(nokey);
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        GoogleSpeech g(nokey, config, std::move(backup));
        g.speakAsync("No key here.");
        check(wait_until([&] { return b->said_count() == 1; }, 5000), "no key -> backup");
        check(!fs::exists(stub_log), "Google never contacted");
    }
    { // F: stop() during a slow request
        reset(); write(control, "slow");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        GoogleSpeech g(profile, config, std::move(backup));
        g.speakAsync("This will be cut off.");
        pause_ms(800);
        check(g.isSpeaking(), "speaking while the request is in flight");
        auto before = std::chrono::steady_clock::now();
        g.stop();
        check(wait_until([&] { return !g.isSpeaking(); }, 1000), "stop() clears isSpeaking at once");
        pause_ms(600);
        check(std::chrono::steady_clock::now() - before < std::chrono::seconds(3), "did not wait for the slow server");
        check(!fs::exists(played) && (b->said_count() == 0), "nothing played, backup not used after stop");
        check(b->stop_count() >= 1, "backup was told to stop too");
        write(control, "ok");
        g.speakAsync("Works after a stop.");
        check(wait_until([&] { return fs::exists(played); }, 8000), "speaks normally after stop()");
    }
    { // G: no backup at all
        reset(); write(control, "error500");
        GoogleSpeech g(profile, config, nullptr);
        g.speakAsync("Nobody to catch this.");
        check(wait_until([&] { return !g.isSpeaking() && fs::exists(stub_log); }, 8000), "no backup: failure is silent and finishes");
    }
    { // H: destructor while busy
        reset(); write(control, "slow");
        auto g = std::make_unique<GoogleSpeech>(profile, config, std::make_unique<FakeBackup>());
        g->speakAsync("Destroyed mid request.");
        pause_ms(500);
        auto before = std::chrono::steady_clock::now();
        g.reset();
        check(std::chrono::steady_clock::now() - before < std::chrono::seconds(3), "destructor does not wait for the slow server");
    }
    { // I: text with no full stop is spoken after flush_ms
        reset();
        GoogleSpeech g(profile, config, std::make_unique<FakeBackup>());
        g.speakAsync("no full stop here");
        pause_ms(100);
        check(!fs::exists(stub_log), "not sent at once");
        check(wait_until([&] { return fs::exists(played); }, 8000), "sent after the quiet time");
    }

    std::printf("%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
