// The remember list's driver (remember_driver.*) end to end: the real JOB_WORKER and Ollama client against a tiny fake Ollama
// that lives inside this test, on a scratch port, with a throwaway profile folder. No real model, no network beyond loopback,
// nothing outside the temp folder is touched. Build and run (from tools/subcon/tests):
//   g++ -std=c++17 -Wall -Wextra -Werror -pthread -I../../../../json/include -I.. -I../../olli_link -o /tmp/remember_driver_test
//       remember_driver_test.cpp ../remember_driver.cpp ../remember_list.cpp ../job_worker.cpp ../ollama_client.cpp
//       ../internal_tools.cpp -lcurl      (all one command line), then run /tmp/remember_driver_test

#include "remember_driver.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
using json = nlohmann::json;
using namespace remember;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

// --- a fake Ollama ---------------------------------------------------------------------------------------------------
class FAKE_OLLAMA {
    public:
        explicit FAKE_OLLAMA(int port) {
            listener = socket(AF_INET, SOCK_STREAM, 0);
            int on = 1;
            setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = htons(static_cast<uint16_t>(port));
            if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 || listen(listener, 4) != 0) {
                std::printf("cannot listen on %d\n", port);
                std::exit(2);
            }
            thread = std::thread([this] { serve(); });
        }
        ~FAKE_OLLAMA() { stop = true; thread.join(); close(listener); }

        // The model's answer for the next request: status and body. content = what the model "said".
        void queue_answer(const json& content) {
            std::lock_guard<std::mutex> lock(mutex);
            answers.push_back({200, json{{"done", true}, {"message", {{"role", "assistant"}, {"content", content.dump()}}}}.dump()});
        }
        void queue_failure() {
            std::lock_guard<std::mutex> lock(mutex);
            answers.push_back({500, "boom"});
        }
        size_t request_count() { std::lock_guard<std::mutex> lock(mutex); return requests.size(); }
        json last_request() { std::lock_guard<std::mutex> lock(mutex); return requests.empty() ? json() : json::parse(requests.back()); }

    private:
        void serve() {
            while (!stop) {
                pollfd p{listener, POLLIN, 0};
                if (poll(&p, 1, 100) <= 0) continue;
                int client = accept(listener, nullptr, nullptr);
                if (client < 0) continue;
                std::string data;
                char buffer[4096];
                size_t body_at = std::string::npos, length = 0;
                while (true) {
                    ssize_t n = read(client, buffer, sizeof buffer);
                    if (n <= 0) break;
                    data.append(buffer, static_cast<size_t>(n));
                    if (body_at == std::string::npos) {
                        body_at = data.find("\r\n\r\n");
                        if (body_at != std::string::npos) {
                            body_at += 4;
                            const size_t at = data.find("Content-Length: ");
                            if (at != std::string::npos) length = static_cast<size_t>(std::stoul(data.substr(at + 16)));
                        }
                    }
                    if (body_at != std::string::npos && data.size() >= body_at + length) break;
                }
                std::pair<int, std::string> answer{200, json{{"done", true}, {"message", {{"role", "assistant"}, {"content", "{\"add\":[],\"update\":[],\"drop\":[]}"}}}}.dump()};
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    requests.push_back(body_at == std::string::npos ? "" : data.substr(body_at));
                    if (!answers.empty()) { answer = answers.front(); answers.pop_front(); }
                }
                std::ostringstream out;
                out << "HTTP/1.1 " << answer.first << " X\r\nContent-Type: application/json\r\nContent-Length: " << answer.second.size()
                    << "\r\nConnection: close\r\n\r\n" << answer.second;
                const std::string text = out.str();
                ssize_t written = write(client, text.data(), text.size());
                (void)written;
                close(client);
            }
        }
        int listener = -1;
        std::atomic<bool> stop{false};
        std::thread thread;
        std::mutex mutex;
        std::deque<std::pair<int, std::string>> answers;
        std::vector<std::string> requests;
};

// --- helpers ----------------------------------------------------------------------------------------------------------
static std::string slurp(const fs::path& p) { std::ifstream in(p, std::ios::binary); std::ostringstream o; o << in.rdbuf(); return o.str(); }
static void spit(const fs::path& p, const std::string& text) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary | std::ios::trunc) << text; }
static void append(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary | std::ios::app) << text; }

struct RIG {
    int wake[2];
    JOB_WORKER worker;
    std::vector<std::string> log;
    SUBCON_REMEMBER driver;
    static int make_pipe(int* fds) { if (pipe(fds) != 0) std::exit(2); return fds[1]; }
    RIG(int port) : wake{-1, -1}, worker(make_pipe(wake)), driver(worker, [this](const std::string& line, bool) { log.push_back(line); }) {
        REMEMBER_CONFIG config;
        config.ollama.host = "127.0.0.1";
        config.ollama.port = port;
        config.interval_minutes = 180;
        driver.set_config(config);
    }
    ~RIG() { worker.stop(); close(wake[0]); close(wake[1]); }

    // Ticks at `now`; if that started a model call, waits for its result and hands it over.
    void run_at(int64_t now) {
        driver.tick(now, true);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (driver.busy() && std::chrono::steady_clock::now() < deadline) {
            JOB_RESULT result;
            if (worker.take_result(result)) driver.on_job_result(result, now);
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    bool log_has(const std::string& part) const {
        for (const std::string& l : log) if (l.find(part) != std::string::npos) return true;
        return false;
    }
};

int main()
{
    const fs::path root = fs::temp_directory_path() / ("remember_driver_test_" + std::to_string(getpid()));
    const fs::path profile = root / "olli_files_tester";   // the user label becomes "Tester"
    const fs::path state_dir = profile / "subcon";
    fs::create_directories(state_dir);
    FAKE_OLLAMA ollama(47795);

    const int64_t t0 = static_cast<int64_t>(std::time(nullptr));
    const std::string today = today_string(t0);

    // Saved reminders: one for in three days, one long over.
    spit(profile / "collection/Olli_Remembers/a_future.txt",
         "Remembered note: dentist\nSaved: " + add_days(today, -1) + " 09:00 (Monday)\nAbout: " + add_days(today, 3) +
         " (Friday)\nContext (olli's wording): x\n\nremind me about the dentist\n");
    spit(profile / "collection/Olli_Remembers/b_old.txt",
         "Remembered note: old\nSaved: " + add_days(today, -40) + " 09:00 (Monday)\nContext (olli's wording): x\n\nsomething from long ago\n");
    // The chat log: the user's words and olli's.
    spit(profile / "chat_log.txt",
         "Olli: \n\nTester: remember that my truck is a Ford\nOlli: Noted, choom.\n\nTester: I prefer window seats when I fly\nOlli: Sure.\n");

    {
        RIG rig(47795);
        rig.driver.load(profile, state_dir, t0);

        // Nothing happens before the first run is due, or while the think cycle is busy.
        rig.driver.tick(t0 + 10, true);
        CHECK(ollama.request_count() == 0 && !rig.driver.busy());
        rig.driver.tick(t0 + 200, false);
        CHECK(ollama.request_count() == 0 && !rig.driver.busy());

        // --- run 1: a saved reminder (no model) and the chat (model) ---
        ollama.queue_answer(json::parse(R"({
            "add":[{"kind":"fact","text":"Drives a Ford truck","until":"","quote":"remember that my truck is a Ford","explicit":true},
                   {"kind":"preference","text":"Prefers window seats","until":"","quote":"I prefer window seats when I fly","explicit":false},
                   {"kind":"fact","text":"Likes boats","until":"","quote":"I never said this at all","explicit":true}],
            "update":[],"drop":[]})"));
        rig.run_at(t0 + 200);
        CHECK(ollama.request_count() == 1);
        const json request = ollama.last_request();
        const std::string prompt = request["messages"][0]["content"].get<std::string>();
        CHECK(prompt.find("remember that my truck is a Ford") != std::string::npos);
        CHECK(prompt.find("Noted, choom") == std::string::npos);                 // olli's own words never go in
        CHECK(request["think"] == false);                                         // no long reasoning for this job
        CHECK(request.contains("format") && request["format"].is_object());
        const std::string file1 = slurp(state_dir / "remember_list.txt");
        CHECK(file1.find("reminder | until " + add_days(today, 3) + " | remind me about the dentist") != std::string::npos);
        CHECK(file1.find("something from long ago") == std::string::npos);        // over: not added
        CHECK(file1.find("fact | Drives a Ford truck") != std::string::npos);
        CHECK(file1.find("window seats") == std::string::npos);                   // a guess: waits for a second time
        CHECK(file1.find("boats") == std::string::npos);                          // the quote was made up
        const json state1 = json::parse(slurp(state_dir / "remember_state.json"));
        CHECK(state1["candidates"].size() == 1 && state1["run_counter"] == 1);
        CHECK(state1["live_offset"] == fs::file_size(profile / "chat_log.txt"));
        CHECK(!state1["live_file_id"].get<std::string>().empty());
        const json tool1 = json::parse(rig.driver.tool_answer(t0 + 200));
        CHECK(tool1["count"] == 2 && tool1["items"].size() == 2);

        // --- run 2: nothing new said: no model call, no change ---
        rig.run_at(t0 + 200 + 11000);
        CHECK(ollama.request_count() == 1);
        CHECK(slurp(state_dir / "remember_list.txt") == file1);

        // --- run 3: the user says the guess again, and also adds a line of their own to the file ---
        append(state_dir / "remember_list.txt", "! I hate loud alarms\n");
        append(profile / "chat_log.txt", "\nOlli: ok\n\nTester: I prefer window seats when I fly, again\nOlli: yes\n");
        ollama.queue_answer(json::parse(R"({"add":[{"kind":"preference","text":"Prefers window seats","until":"","quote":"I prefer window seats when I fly","explicit":false}],"update":[],"drop":[]})"));
        rig.run_at(t0 + 200 + 2 * 11000);
        CHECK(ollama.request_count() == 2);
        const std::string prompt3 = ollama.last_request()["messages"][0]["content"].get<std::string>();
        CHECK(prompt3.find("I hate loud alarms") != std::string::npos);                     // the user's own line is shown, as theirs
        CHECK(prompt3.find("the user's own line") != std::string::npos);
        CHECK(prompt3.find("remember that my truck is a Ford") == std::string::npos);        // old words are not sent again
        const std::string file3 = slurp(state_dir / "remember_list.txt");
        CHECK(file3.find("preference | Prefers window seats") != std::string::npos);       // second sighting: now a real line
        CHECK(file3.find("! I hate loud alarms") != std::string::npos);                       // never touched
        CHECK(json::parse(slurp(state_dir / "remember_state.json"))["candidates"].empty());

        // --- run 4: the model fails: nothing changes, and the same words are tried again later ---
        append(profile / "chat_log.txt", "\nTester: my favorite film is Blade Runner\nOlli: nice\n");
        const std::string before_fail = slurp(state_dir / "remember_state.json");
        ollama.queue_failure();
        const int64_t t4 = t0 + 200 + 3 * 11000;
        rig.run_at(t4);
        CHECK(ollama.request_count() == 3);
        CHECK(slurp(state_dir / "remember_list.txt") == file3);
        CHECK(rig.log_has("the model did not answer"));
        const json state_fail = json::parse(slurp(state_dir / "remember_state.json"));
        CHECK(state_fail["run_counter"] == json::parse(before_fail)["run_counter"]);          // a failed run is not a sighting
        CHECK(state_fail["live_offset"] == json::parse(before_fail)["live_offset"]);          // and no words were used up
        ollama.queue_answer(json::parse(R"({"add":[{"kind":"preference","text":"Favorite film is Blade Runner","until":"","quote":"my favorite film is Blade Runner","explicit":true}],"update":[],"drop":[]})"));
        rig.run_at(t4 + 1800 + 1);   // the retry comes 30 minutes after a failure
        CHECK(ollama.request_count() == 4);
        CHECK(ollama.last_request()["messages"][0]["content"].get<std::string>().find("Blade Runner") != std::string::npos);
        CHECK(slurp(state_dir / "remember_list.txt").find("Favorite film is Blade Runner") != std::string::npos);
    }

    // --- olli restarts: chat_log.txt is archived (renamed) and a new one starts; subcon restarts too ---
    {
        const fs::path live = profile / "chat_log.txt";
        append(live, "\nTester: remember that my cat is named Pixel\nOlli: noted\n");   // said just before the restart, never read
        fs::create_directories(profile / "chat_logs");
        fs::rename(live, profile / "chat_logs" / "261224.1200.chat_log.txt");
        spit(live, "Olli: \n\nTester: the new session starts with this about my garden\nOlli: hm\n");

        RIG rig(47795);
        rig.driver.load(profile, state_dir, t0 + 100000);
        ollama.queue_answer(json::parse(R"({"add":[],"update":[],"drop":[]})"));
        const size_t before = ollama.request_count();
        rig.run_at(t0 + 100000 + 200);
        CHECK(ollama.request_count() == before + 1);
        const std::string p = ollama.last_request()["messages"][0]["content"].get<std::string>();
        CHECK(p.find("my cat is named Pixel") != std::string::npos);        // the tail of the archived file was not lost
        CHECK(p.find("my garden") != std::string::npos);                    // and the new file is read from its top
        CHECK(p.find("my favorite film is") == std::string::npos);            // what was read before is not read again
    }

    // --- switched off in settings ---
    {
        RIG rig(47795);
        REMEMBER_CONFIG config;
        config.enabled = false;
        rig.driver.set_config(config);
        rig.driver.load(profile, state_dir, t0);
        const size_t before = ollama.request_count();
        rig.run_at(t0 + 99999999);
        CHECK(ollama.request_count() == before);
    }

    // --- no list file and nothing to say: the file is still created, with its help header ---
    {
        const fs::path other = root / "olli_files_quiet";
        fs::create_directories(other / "subcon");
        RIG rig(47795);
        rig.driver.load(other, other / "subcon", t0);
        rig.run_at(t0 + 200);
        const std::string file = slurp(other / "subcon" / "remember_list.txt");
        CHECK(!file.empty() && file[0] == '#');
        CHECK(json::parse(rig.driver.tool_answer(t0 + 300))["count"] == 0);
    }

    std::error_code ec;
    fs::remove_all(root, ec);
    if (failures == 0) std::printf("remember_driver_test: all ok\n");
    return failures == 0 ? 0 : 1;
}
