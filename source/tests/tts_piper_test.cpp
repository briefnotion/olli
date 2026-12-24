// Stand-alone test of source/tts_piper.cpp (not part of the olli build). Run tests/tts_piper_test.sh, which builds this
// against the real tts_piper.cpp and tts_sentences.cpp. A fake "python" script stands in for Piper, so nothing is installed.
#include "../tts_piper.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++fails; }
static std::string slurp(const fs::path& p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }
static int count_lines(const fs::path& p) { std::ifstream f(p); std::string l; int n = 0; while (std::getline(f, l)) ++n; return n; }
static void write(const fs::path& p, const std::string& t) { std::ofstream(p) << t; }
// The Piper settings live in the "tts"/"piper" section of the profile's settings.json (profile_settings.h).
static void put_section(const fs::path& dir, const std::string& section_text) { write(dir / "settings.json", "{\"tts\":{\"piper\":" + section_text + "}}"); }
static bool has(const std::string& t, const std::string& part) { return t.find(part) != std::string::npos; }
static void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static bool wait_until(const std::function<bool()>& done, int ms) { for (int i = 0; i < ms / 20; ++i) { if (done()) return true; pause_ms(20); } return done(); }

class FakeBackup : public SpeechEngine
{
    public:
        size_t said_count() const { std::lock_guard<std::mutex> l(m); return said_.size(); }
        std::string said_at(size_t i) const { std::lock_guard<std::mutex> l(m); return i < said_.size() ? said_[i] : ""; }
        void speakAsync(const std::string& t) override { std::lock_guard<std::mutex> l(m); said_.push_back(t); until = std::chrono::steady_clock::now() + std::chrono::milliseconds(150); }
        void stop() override { std::lock_guard<std::mutex> l(m); until = std::chrono::steady_clock::now(); }
        bool isSpeaking() const override { std::lock_guard<std::mutex> l(m); return std::chrono::steady_clock::now() < until; }
    private:
        mutable std::mutex m;
        std::vector<std::string> said_;
        std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now();
};

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: tts_piper_test WORKDIR\n"); return 2; }
    const fs::path work = argv[1];
    const auto test_start = fs::file_time_type::clock::now();       // temp files older than this are not ours
    fs::create_directories(work);

    std::printf("config\n");
    fs::create_directories(work / "cfg");
    PIPER_VOICE_CONFIG cfg; std::string problem;
    check(PIPER_VOICE_CONFIG::load(work / "cfg", cfg, problem) && !cfg.enabled && problem.empty(), "no file: not enabled, no problem");
    put_section(work / "cfg", "{\"engine\":\"piper\",\"voice\":\"en_US-ryan-high\",\"length_scale\":9,\"timeout_seconds\":1}");
    check(PIPER_VOICE_CONFIG::load(work / "cfg", cfg, problem) && cfg.enabled && cfg.voice == "en_US-ryan-high", "file read");
    check(cfg.length_scale == 2.0 && cfg.timeout_seconds == 3, "numbers clamped");
    check(PiperSpeech::wanted(work / "cfg"), "wanted() true");
    check(cfg.fast_length_scale == 0.0 && cfg.fast_at_chars == 600, "speed-up is off by default");
    put_section(work / "cfg", "{\"engine\":\"piper\",\"fast_length_scale\":0.1,\"fast_at_chars\":5}");
    check(PIPER_VOICE_CONFIG::load(work / "cfg", cfg, problem) && cfg.fast_length_scale == 0.75 && cfg.fast_at_chars == 100, "speed-up numbers clamped");
    put_section(work / "cfg", "{\"engine\":\"piper\",\"fast_length_scale\":0.85,\"fast_at_chars\":900}");
    check(PIPER_VOICE_CONFIG::load(work / "cfg", cfg, problem) && cfg.fast_length_scale == 0.85 && cfg.fast_at_chars == 900, "speed-up numbers read");
    put_section(work / "cfg", "{\"engine\":\"piper\",\"voice\":\"../../etc/passwd\"}");
    check(PIPER_VOICE_CONFIG::load(work / "cfg", cfg, problem) && cfg.voice == "en_GB-alan-medium" && !problem.empty(), "a voice that is a path is refused");
    put_section(work / "cfg", "{\"engine\":\"google\"}");
    check(!PiperSpeech::wanted(work / "cfg"), "engine google: wanted() false");
    put_section(work / "cfg", "\"nope\"");
    check(!PIPER_VOICE_CONFIG::load(work / "cfg", cfg, problem) && !problem.empty() && !PiperSpeech::wanted(work / "cfg"), "a section that is not an object: problem reported, not wanted");
    write(work / "cfg/settings.json", "nope");
    check(PIPER_VOICE_CONFIG::load(work / "cfg", cfg, problem) && !cfg.enabled && !PiperSpeech::wanted(work / "cfg"), "a damaged settings file: not wanted");

    std::printf("engine with a fake piper\n");
    // <piper_dir>/venv/bin/python is a script. It reads the mode from $FAKE_DIR/mode and logs "model|length_scale|text".
    const fs::path piper = work / "piper";
    fs::create_directories(piper / "venv/bin");
    fs::create_directories(piper / "voices");
    write(piper / "voices/en_GB-alan-medium.onnx", "x");
    write(work / "template.wav", tts_text::to_wav(std::string(4800, '\x01'), "rate=22050"));
    write(piper / "venv/bin/python",
        "#!/bin/bash\n"
        "model=; out=; ls=; text=\"${@: -1}\"\n"
        "while [ $# -gt 0 ]; do case \"$1\" in -m) [ \"$2\" != piper ] && model=\"$2\"; shift 2;; -f) out=\"$2\"; shift 2;; --length-scale) ls=\"$2\"; shift 2;; *) shift;; esac; done\n"
        "echo \"$(basename \"$model\")|$ls|$text\" >> \"$FAKE_DIR/calls.txt\"\n"
        "mode=$(cat \"$FAKE_DIR/mode\" 2>/dev/null || echo ok)\n"
        "case \"$mode\" in\n"
        "  ok) cp \"$FAKE_DIR/template.wav\" \"$out\";;\n"
        "  fail) echo 'boom: model is broken' >&2; exit 3;;\n"
        "  empty) : ;;\n"
        "  slow) sleep 6; cp \"$FAKE_DIR/template.wav\" \"$out\";;\n"
        "esac\n");
    fs::permissions(piper / "venv/bin/python", fs::perms::owner_all);
    setenv("FAKE_DIR", work.c_str(), 1);

    const fs::path profile = work / "profile";
    fs::create_directories(profile);
    const fs::path played = work / "played.txt";
    const fs::path calls = work / "calls.txt";
    PIPER_VOICE_CONFIG config;
    config.enabled = true;
    config.piper_dir = piper.string();
    config.player = {"sh", "-c", "wc -c < \"$1\" >> " + played.string(), "sh"};
    config.flush_ms = 300;
    config.timeout_seconds = 3;
    config.blocked_seconds = 1;
    auto reset = [&] { fs::remove(played); fs::remove(calls); fs::remove(profile / "tts_piper_log.txt"); write(work / "mode", "ok"); };

    { // A: normal
        reset();
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        PiperSpeech p(profile, work / "shared", config, std::move(backup));
        p.speakAsync("<prosody>Hello</prosody> there. Second one &amp; last.");
        check(p.isSpeaking(), "isSpeaking true at once");
        check(wait_until([&] { return fs::exists(played) && count_lines(played) == 2; }, 8000), "two sentences played");
        check(wait_until([&] { return !p.isSpeaking(); }, 2000), "isSpeaking false afterwards");
        std::string c = slurp(calls);
        check(count_lines(calls) == 2 && has(c, "en_GB-alan-medium.onnx|1.000000|Hello there.") && has(c, "|Second one & last."), "piper got plain text, default voice, length scale");
        check(c.find("Hello there.") < c.find("Second one"), "in order");
        check(slurp(played).find("4844") != std::string::npos, "played the file piper made");
        check(b->said_count() == 0, "backup not used");
        check(has(slurp(profile / "tts_piper_log.txt"), "Piper voice started: voice en_GB-alan-medium"), "start-up logged");
    }
    { // B: failure -> backup, rest, then back
        reset(); write(work / "mode", "fail");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        PiperSpeech p(profile, work / "shared", config, std::move(backup));
        p.speakAsync("First fails. Second goes straight to backup.");
        check(wait_until([&] { return b->said_count() == 2; }, 8000), "both sentences went to the backup");
        check(count_lines(calls) == 1, "piper run once only (resting after the failure)");
        check(has(slurp(profile / "tts_piper_log.txt"), "boom: model is broken") && has(slurp(profile / "tts_piper_log.txt"), "exit 3"), "failure logged with piper's own message");
        write(work / "mode", "ok");
        pause_ms(1300);
        p.speakAsync("Back to piper.");
        check(wait_until([&] { return fs::exists(played); }, 8000), "after the rest piper is used again");
    }
    { // C: no audio made
        reset(); write(work / "mode", "empty");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        PiperSpeech p(profile, work / "shared", config, std::move(backup));
        p.speakAsync("Silent one.");
        check(wait_until([&] { return b->said_count() == 1; }, 8000) && has(slurp(profile / "tts_piper_log.txt"), "no audio"), "empty file -> backup, logged");
    }
    { // D: timeout
        reset(); write(work / "mode", "slow");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        PiperSpeech p(profile, work / "shared", config, std::move(backup));
        p.speakAsync("Too slow.");
        check(wait_until([&] { return b->said_count() == 1; }, 8000) && has(slurp(profile / "tts_piper_log.txt"), "took more than 3 s"), "timeout -> backup, logged");
    }
    { // E: not installed
        reset();
        PIPER_VOICE_CONFIG missing = config; missing.piper_dir = (work / "nowhere").string();
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        PiperSpeech p(profile, work / "shared", missing, std::move(backup));
        p.speakAsync("Nothing installed.");
        check(wait_until([&] { return b->said_count() == 1; }, 5000), "not installed -> backup");
        check(has(slurp(profile / "tts_piper_log.txt"), "NOT INSTALLED") && !fs::exists(calls), "start-up line says so, piper never run");
    }
    { // F: default folder = <shared>/models/piper
        reset();
        fs::create_directories(work / "shared/models");
        fs::copy(piper, work / "shared/models/piper", fs::copy_options::recursive);
        PIPER_VOICE_CONFIG dflt = config; dflt.piper_dir.clear();
        PiperSpeech p(profile, work / "shared", dflt, nullptr);
        p.speakAsync("Default folder.");
        check(wait_until([&] { return fs::exists(played); }, 8000), "found in <shared>/models/piper");
    }
    { // G: stop() while piper runs
        reset(); write(work / "mode", "slow");
        auto backup = std::make_unique<FakeBackup>(); FakeBackup* b = backup.get();
        PiperSpeech p(profile, work / "shared", config, std::move(backup));
        p.speakAsync("Will be cut.");
        pause_ms(600);
        check(p.isSpeaking(), "speaking while piper runs");
        auto t0 = std::chrono::steady_clock::now();
        p.stop();
        check(wait_until([&] { return !p.isSpeaking(); }, 1000), "stop() clears isSpeaking");
        pause_ms(800);
        check(!fs::exists(played) && b->said_count() == 0, "nothing played, backup not used");
        check(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3), "did not wait for the slow run");
        write(work / "mode", "ok");
        p.speakAsync("Works again.");
        check(wait_until([&] { return fs::exists(played); }, 8000), "speaks after stop()");
    }
    { // G2: speed follows the amount of text waiting
        reset();
        PIPER_VOICE_CONFIG quick = config; quick.fast_length_scale = 0.8; quick.fast_at_chars = 100;
        PiperSpeech p(profile, work / "shared", quick, nullptr);
        const std::string sentence = std::string(59, 'a') + ".";                 // 60 characters
        p.speakAsync(sentence + " " + sentence + " " + sentence);
        check(wait_until([&] { return count_lines(calls) == 2; }, 8000), "text made in two runs");
        std::string c = slurp(calls);
        const size_t first = c.find("|0.800000|"), last = c.find("|0.880000|");
        check(first != std::string::npos && last != std::string::npos && first < last, "lots waiting: fast; the last one, little waiting: closer to normal");
        pause_ms(300);
        reset();
        PiperSpeech q(profile, work / "shared", config, nullptr);                // speed-up off
        q.speakAsync(sentence + " " + sentence + " " + sentence);
        check(wait_until([&] { return count_lines(calls) == 2; }, 8000) && !has(slurp(calls), "|0.8"), "off: always the normal speed");
    }
    { // H: destructor while busy, no leftover temp files
        reset(); write(work / "mode", "slow");
        auto p = std::make_unique<PiperSpeech>(profile, work / "shared", config, std::make_unique<FakeBackup>());
        p->speakAsync("Destroyed mid run.");
        pause_ms(500);
        auto t0 = std::chrono::steady_clock::now();
        p.reset();
        check(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3), "destructor does not wait for the slow run");
        int left = 0;
        for (const auto& e : fs::directory_iterator(fs::temp_directory_path()))
            if (e.path().filename().string().rfind("tts_", 0) == 0 && fs::last_write_time(e.path()) >= test_start) ++left;
        check(left == 0, "no tts_* temp files from this run left behind");
    }

    std::printf("%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
