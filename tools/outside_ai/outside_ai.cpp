// outside_ai - a door for outside programs (Claude Code first) to send olli a plain-words message.
//
//   outside program --HTTP, 127.0.0.1:47604--> outside_ai --olli_link, :47601--> olli
//
// Two calls. POST /say: the text is checked, labelled as coming from a program (not the user) and sent to
// olli as a message-only `event`; olli's own model decides what to do with it, and the caller is told only
// that it was handed over. POST /ask: the same, but the message also carries a request id and asks olli to
// answer by calling the tool reply_to_outside; the HTTP call stays open until that call arrives (or a
// time limit passes) and then returns olli's answer. The answer travels as an ordinary olli -> tool call,
// so olli itself needs no change. See ../../OUTSIDE_AI.md.
//
// Everything runs in one select() loop on one thread, like the other tools: the olli link, the listening
// socket and the few open HTTP connections. The HTTP handling is a small hand-written reader (loopback,
// tiny bodies, one request per connection) so the tool needs no extra library.
//
// The profile folder (where the config, the keys and the log live) is learned from olli's identity message,
// like the mcp_bridge. Until olli names a profile every call is answered 503.
//
// Registers two tools for olli's model. get_outside_requests (read-only): the last few messages that came in,
// so the model can answer "who has been sending you messages?" - it stays FIRST in the register message
// because the single-instance lock is named after the first tool (and a tool that registers nothing would
// share the lock name "unknown" with other such tools). reply_to_outside: the answer to a /ask.

#include <nlohmann/json.hpp>

#include "olli_link.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

using json = nlohmann::json;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

    constexpr int DEFAULT_PORT = 47604;                  // 47601 tools, 47602 web, 47603 subcon
    constexpr size_t MAX_HEADER_BYTES = 8192;
    constexpr size_t MAX_BODY_BYTES = 4096;
    constexpr size_t MAX_CONNECTIONS = 8;
    constexpr int CONNECTION_TIMEOUT_SECONDS = 3;        // a client has this long to send a whole request
    constexpr int DUPLICATE_WINDOW_SECONDS = 30;         // the same text from the same caller inside this is dropped
    constexpr int DEFAULT_MAX_PER_MINUTE = 6;            // per caller, unless its config entry says otherwise
    constexpr int GLOBAL_MAX_PER_MINUTE = 20;            // all callers together
    constexpr size_t DEFAULT_MAX_TEXT = 300;
    constexpr size_t LOG_TEXT_CHARS = 80;
    constexpr int LOG_TAIL_LINES = 10;
    constexpr size_t MIN_KEY_CHARS = 16;
    constexpr int DEFAULT_ASK_TIMEOUT_SECONDS = 60;      // how long /ask waits for olli's reply_to_outside
    constexpr size_t MAX_PENDING_ASKS = 4;               // /ask calls waiting for an answer at once
    constexpr size_t MAX_REPLY_CHARS = 1000;

    void say(const std::string& line)
    {
        std::cout << "[outside_ai] " << line << std::endl;
    }

    std::string now_text()
    {
        std::time_t t = std::time(nullptr);
        char buffer[32];
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        return buffer;
    }

    // ---- profile folder ------------------------------------------------------------------------------------------
    // Independent copies of the mcp_bridge's helpers (tools/ does not share code between tools).

    bool plain_name_ok(const std::string& name, bool allow_empty)
    {
        if (name.empty()) return allow_empty;
        if (name.size() > 64) return false;
        for (char c : name) {
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
        }
        return true;
    }

    fs::path profile_dir_for_name(const std::string& name)
    {
        const char* home = std::getenv("HOME");
        fs::path base = (home != nullptr && *home != '\0') ? fs::path(home) : fs::path("/tmp");
        return base / (name.empty() ? "olli_files" : "olli_files_" + name);
    }

    // ---- small text helpers --------------------------------------------------------------------------------------

    std::string trim(const std::string& text)
    {
        size_t first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        size_t last = text.find_last_not_of(" \t\r\n");
        return text.substr(first, last - first + 1);
    }

    std::string lower(std::string text)
    {
        for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    std::string read_file(const fs::path& path)
    {
        std::ifstream file(path);
        if (!file) return "";
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    // One line: control characters (newlines included) become spaces, runs of spaces collapse, ends trimmed.
    // Bytes of UTF-8 text (above 0x7f) pass through untouched.
    std::string one_line(const std::string& text)
    {
        std::string out;
        bool last_was_space = true;
        for (char c : text) {
            unsigned char u = static_cast<unsigned char>(c);
            bool blank = (u < 0x20 || u == 0x7f || u == ' ');
            if (blank) {
                if (!last_was_space) out += ' ';
                last_was_space = true;
            } else {
                out += c;
                last_was_space = false;
            }
        }
        return trim(out);
    }

    // Takes as long for a wrong key as for a right one, so the time can't be used to guess a key.
    bool same_text(const std::string& a, const std::string& b)
    {
        unsigned char difference = (a.size() == b.size()) ? 0 : 1;
        size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; ++i) difference |= static_cast<unsigned char>(a[i] ^ b[i]);
        return difference == 0;
    }

    // 32 random bytes from the kernel, as 64 hex characters.
    bool make_key(std::string& key)
    {
        unsigned char bytes[32];
        std::ifstream random("/dev/urandom", std::ios::binary);
        if (!random.read(reinterpret_cast<char*>(bytes), sizeof(bytes))) return false;
        static const char* digits = "0123456789abcdef";
        key.clear();
        for (unsigned char b : bytes) {
            key += digits[b >> 4];
            key += digits[b & 15];
        }
        return true;
    }

    // ---- config --------------------------------------------------------------------------------------------------

    struct CALLER
    {
        std::string key;
        int max_per_minute = DEFAULT_MAX_PER_MINUTE;
        std::deque<Clock::time_point> accepted;          // when its last messages were accepted (for the rate limit)
        std::deque<std::pair<std::string, Clock::time_point>> recent_texts;   // what it said lately (for dropping repeats)
    };

    struct SETTINGS
    {
        size_t max_text = DEFAULT_MAX_TEXT;
        std::map<std::string, CALLER> callers;
    };

    fs::path config_path(const fs::path& dir) { return dir / "outside_ai.json"; }
    fs::path log_path(const fs::path& dir) { return dir / "outside_ai_log.txt"; }

    // Reads outside_ai.json from the profile folder. A missing file is written with no callers (so nothing is
    // allowed until one is added); a caller whose key can't be read is skipped and said so. False only if the
    // file exists but is not usable JSON.
    bool load_settings(const fs::path& dir, SETTINGS& settings, std::string& problem)
    {
        settings = SETTINGS{};
        fs::path path = config_path(dir);

        if (!fs::exists(path)) {
            std::error_code error;
            fs::create_directories(dir, error);
            std::ofstream file(path);
            file << json({{"max_text", DEFAULT_MAX_TEXT}, {"callers", json::object()}}).dump(2) << "\n";
            say("wrote " + path.string() + " with no callers - nothing is allowed until one is added (see --new-caller)");
            return true;
        }

        json config;
        try {
            config = json::parse(read_file(path));
        } catch (const std::exception& error) {
            problem = path.string() + " is not valid JSON: " + error.what();
            return false;
        }

        settings.max_text = config.value("max_text", DEFAULT_MAX_TEXT);
        if (!config.contains("callers") || !config["callers"].is_object()) return true;

        for (auto& [name, entry] : config["callers"].items()) {
            if (!plain_name_ok(name, false) || !entry.is_object()) {
                say("caller '" + name + "' skipped: the name or entry is not usable");
                continue;
            }
            // The key file must sit in the profile folder: a plain file name, no folders.
            std::string key_file = entry.value("key_file", "");
            if (key_file.empty() || key_file.find('/') != std::string::npos || key_file.find('\\') != std::string::npos || key_file == "..") {
                say("caller '" + name + "' skipped: key_file must be a plain file name in the profile folder");
                continue;
            }
            std::string key = trim(read_file(dir / key_file));
            if (key.size() < MIN_KEY_CHARS) {
                say("caller '" + name + "' skipped: its key file is missing or shorter than " + std::to_string(MIN_KEY_CHARS) + " characters");
                continue;
            }
            CALLER caller;
            caller.key = key;
            caller.max_per_minute = entry.value("max_per_minute", DEFAULT_MAX_PER_MINUTE);
            settings.callers.emplace(name, std::move(caller));
        }
        return true;
    }

    // --new-caller NAME: makes a key file (mode 0600) and adds the caller to the config. Prints where, never the key.
    int add_caller(const fs::path& dir, const std::string& name)
    {
        if (!plain_name_ok(name, false)) {
            std::cerr << "A caller name may only use letters, digits, '_' and '-'.\n";
            return 1;
        }
        std::error_code error;
        fs::create_directories(dir, error);

        json config = {{"max_text", DEFAULT_MAX_TEXT}, {"callers", json::object()}};
        if (fs::exists(config_path(dir))) {
            try {
                config = json::parse(read_file(config_path(dir)));
            } catch (const std::exception& parse_error) {
                std::cerr << config_path(dir) << " is not valid JSON: " << parse_error.what() << "\n";
                return 1;
            }
        }
        if (!config.contains("callers") || !config["callers"].is_object()) config["callers"] = json::object();
        if (config["callers"].contains(name)) {
            std::cerr << "Caller '" << name << "' already exists in " << config_path(dir) << "\n";
            return 1;
        }

        std::string key;
        if (!make_key(key)) {
            std::cerr << "Could not read random bytes from /dev/urandom.\n";
            return 1;
        }
        std::string key_file = "outside_ai_key_" + name + ".txt";
        fs::path key_path = dir / key_file;
        int fd = open(key_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0) {
            std::cerr << "Could not create " << key_path << " (does it already exist?)\n";
            return 1;
        }
        std::string line = key + "\n";
        bool wrote = write(fd, line.data(), line.size()) == static_cast<ssize_t>(line.size());
        close(fd);
        if (!wrote) {
            std::cerr << "Could not write " << key_path << "\n";
            return 1;
        }

        config["callers"][name] = {{"key_file", key_file}, {"max_per_minute", DEFAULT_MAX_PER_MINUTE}};
        std::ofstream file(config_path(dir));
        file << config.dump(2) << "\n";

        std::cout << "Caller '" << name << "' added.\n  config:   " << config_path(dir).string()
                  << "\n  key file: " << key_path.string() << "  (mode 0600, the key is not printed)\n"
                  << "Restart outside_ai, or reconnect olli, for it to be picked up.\n";
        return 0;
    }

    // ---- the registered tool -------------------------------------------------------------------------------------

    json make_register_message()
    {
        return {
            {"type", "register"},
            {"tools", json::array({
                {
                    {"name", "get_outside_requests"},
                    {"description", "Lists the most recent messages that outside programs (such as an AI coding assistant) sent to olli through the outside AI door, with when, who and whether each was accepted. Use it only when the user asks who or what has been sending messages to olli."},
                    {"parameters", {{"type", "object"}, {"properties", json::object()}}}
                },
                {
                    {"name", "reply_to_outside"},
                    {"description", "Sends an answer back to an outside program (such as an AI coding assistant) that asked you something and gave you a request id. Use it only when a message from an outside program tells you to reply and gives a request id, after you have done what it asked. Give the request id exactly as it was given."},
                    {"parameters", {
                        {"type", "object"},
                        {"properties", {
                            {"request_id", {{"type", "string"}, {"description", "The request id from the outside program's message, for example r3fa9c1"}}},
                            {"text", {{"type", "string"}, {"description", "One plain sentence: what you did or what you found."}}}
                        }},
                        {"required", json::array({"request_id", "text"})}
                    }}
                }
            })}
        };
    }

    // ---- HTTP ----------------------------------------------------------------------------------------------------

    struct CONNECTION
    {
        int fd = -1;
        std::string buffer;
        Clock::time_point started;
        bool held = false;               // a /ask waiting for olli's answer: no 3 second limit, only watched for the client leaving
    };

    struct REQUEST
    {
        std::string method;
        std::string path;
        std::map<std::string, std::string> headers;      // names lower-cased
        std::string body;
    };

    struct RESPONSE
    {
        RESPONSE() = default;
        RESPONSE(int response_code, json response_body, std::string hold = "") : code(response_code), body(std::move(response_body)), hold_request_id(std::move(hold)) {}

        int code = 200;
        json body;
        std::string hold_request_id;     // set for an accepted /ask: the connection stays open until the answer comes
    };

    const char* reason_for(int code)
    {
        switch (code) {
            case 200: return "OK";
            case 400: return "Bad Request";
            case 401: return "Unauthorized";
            case 403: return "Forbidden";
            case 404: return "Not Found";
            case 413: return "Payload Too Large";
            case 429: return "Too Many Requests";
            case 503: return "Service Unavailable";
            case 504: return "Gateway Timeout";
            default:  return "Error";
        }
    }

    void send_response(int fd, const RESPONSE& response)
    {
        std::string body = response.body.dump();
        std::string head = "HTTP/1.1 " + std::to_string(response.code) + " " + reason_for(response.code) + "\r\n"
                           "Content-Type: application/json\r\n"
                           "Content-Length: " + std::to_string(body.size()) + "\r\n"
                           "Connection: close\r\n\r\n";
        std::string all = head + body;
        // A small answer to a client that is waiting for it: one send is enough; if the client has already gone
        // the error is ignored.
        send(fd, all.data(), all.size(), MSG_NOSIGNAL);
    }

    RESPONSE error_response(int code, const std::string& message)
    {
        return {code, {{"ok", false}, {"error", message}}};
    }

    enum class PARSE { NEED_MORE, DONE, TOO_BIG, BAD };

    // Tries to read one complete request out of what has arrived so far.
    PARSE parse_request(const std::string& data, REQUEST& request)
    {
        size_t end_of_headers = data.find("\r\n\r\n");
        if (end_of_headers == std::string::npos) {
            return data.size() > MAX_HEADER_BYTES ? PARSE::TOO_BIG : PARSE::NEED_MORE;
        }
        if (end_of_headers > MAX_HEADER_BYTES) return PARSE::TOO_BIG;

        size_t line_end = data.find("\r\n");
        std::string request_line = data.substr(0, line_end);
        size_t first_space = request_line.find(' ');
        size_t second_space = request_line.find(' ', first_space == std::string::npos ? 0 : first_space + 1);
        if (first_space == std::string::npos || second_space == std::string::npos) return PARSE::BAD;
        request.method = request_line.substr(0, first_space);
        request.path = request_line.substr(first_space + 1, second_space - first_space - 1);

        size_t position = line_end + 2;
        while (position < end_of_headers) {
            size_t next = data.find("\r\n", position);
            std::string line = data.substr(position, next - position);
            position = next + 2;
            size_t colon = line.find(':');
            if (colon == std::string::npos) return PARSE::BAD;
            request.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
        }

        size_t body_length = 0;
        auto length = request.headers.find("content-length");
        if (length != request.headers.end()) {
            try {
                body_length = static_cast<size_t>(std::stoul(length->second));
            } catch (const std::exception&) {
                return PARSE::BAD;
            }
        }
        if (body_length > MAX_BODY_BYTES) return PARSE::TOO_BIG;

        size_t body_start = end_of_headers + 4;
        if (data.size() < body_start + body_length) return PARSE::NEED_MORE;
        request.body = data.substr(body_start, body_length);
        return PARSE::DONE;
    }

    // ---- the door ------------------------------------------------------------------------------------------------

    // A /ask waiting for olli's reply_to_outside, and an answer ready to go out on its held connection.
    struct PENDING_ASK
    {
        std::string caller;
        int fd = -1;
        Clock::time_point deadline;
    };

    struct COMPLETED_ASK
    {
        int fd = -1;
        RESPONSE response;
    };

    class DOOR
    {
        public:
            DOOR(OLLI_LINK& olli_link, int ask_timeout) : link(olli_link), ask_timeout_seconds(ask_timeout) {}

            // Called with the folder the profile lives in; loads its config and keys.
            void activate(const fs::path& dir, const std::string& label)
            {
                SETTINGS loaded;
                std::string problem;
                if (!load_settings(dir, loaded, problem)) {
                    say("cannot use profile " + label + ": " + problem + " - the door stays closed");
                    deactivate();
                    return;
                }
                settings = std::move(loaded);
                profile_dir = dir;
                profile_label = label;
                active = true;
                say("profile " + label + ": " + std::to_string(settings.callers.size()) + " caller(s) allowed");
            }

            void deactivate()
            {
                fail_all_pending("olli disconnected before it answered");
                if (active) say("profile " + profile_label + " unloaded - the door is closed");
                active = false;
                settings = SETTINGS{};
                global_accepted.clear();
            }

            bool is_active() const { return active; }
            const std::string& label() const { return profile_label; }

            // The answer for get_outside_requests: the last few lines of the log.
            std::string recent_requests() const
            {
                if (!active) return "No profile is loaded, so there is no record of outside messages.";
                std::ifstream file(log_path(profile_dir));
                std::deque<std::string> tail;
                std::string line;
                while (std::getline(file, line)) {
                    tail.push_back(line);
                    if (tail.size() > static_cast<size_t>(LOG_TAIL_LINES)) tail.pop_front();
                }
                if (tail.empty()) return "No outside program has sent a message yet.";
                std::string text = "Most recent messages from outside programs (oldest first):\n";
                for (const auto& entry : tail) text += entry + "\n";
                return text;
            }

            // connection_fd is the HTTP connection the request came in on: a /ask keeps it open until olli answers.
            RESPONSE handle(const REQUEST& request, int connection_fd)
            {
                // Browsers add an Origin header to requests a web page makes; a program on this machine does not.
                if (request.headers.count("origin")) {
                    return finish("unknown", request.path, "refused: browser request", "", error_response(403, "requests from a web page are refused"));
                }
                if (!active) {
                    return finish("unknown", request.path, "refused: no profile", "", error_response(503, "olli has not said which profile is in use yet"));
                }

                std::string caller_name = "unknown";
                CALLER* caller = nullptr;
                auto key = request.headers.find("x-olli-key");
                if (key != request.headers.end()) {
                    // Every caller is compared, with no early exit, so the time says nothing about which matched.
                    for (auto& [name, candidate] : settings.callers) {
                        if (same_text(candidate.key, key->second)) {
                            caller = &candidate;
                            caller_name = name;
                        }
                    }
                }
                if (caller == nullptr) {
                    return finish("unknown", request.path, "refused: bad or missing key", "", error_response(401, "missing or wrong key"));
                }

                if (request.method == "GET" && request.path == "/status") {
                    return finish(caller_name, "/status", "ok", "", {200, {{"ok", true}, {"olli_connected", link.is_connected()}, {"profile", profile_label}}});
                }
                const bool is_ask = request.path == "/ask";
                if (!(request.method == "POST" && (request.path == "/say" || is_ask))) {
                    return finish(caller_name, request.path, "refused: unknown call", "", error_response(404, "unknown call - use POST /say, POST /ask or GET /status"));
                }

                // The text: JSON {"text": "..."} or, for a plain-text body, the body itself.
                std::string text;
                auto content_type = request.headers.find("content-type");
                bool is_json = content_type != request.headers.end() && lower(content_type->second).find("json") != std::string::npos;
                if (is_json) {
                    try {
                        json body = json::parse(request.body);
                        if (body.is_object() && body.contains("text") && body["text"].is_string()) text = body["text"].get<std::string>();
                    } catch (const std::exception&) {
                    }
                } else {
                    text = request.body;
                }
                text = one_line(text);
                if (text.empty()) {
                    return finish(caller_name, request.path, "refused: no text", "", error_response(400, "no text - send {\"text\": \"...\"} or a plain-text body"));
                }
                if (text.size() > settings.max_text) {
                    return finish(caller_name, request.path, "refused: too long", text, error_response(413, "text is longer than " + std::to_string(settings.max_text) + " characters"));
                }
                if (!link.is_connected()) {
                    return finish(caller_name, request.path, "refused: olli not connected", text, error_response(503, "olli is not connected"));
                }
                if (is_ask && pending_asks.size() >= MAX_PENDING_ASKS) {
                    return finish(caller_name, request.path, "refused: too many waiting", text, error_response(429, "too many questions are already waiting for olli"));
                }

                // The same words from the same caller twice inside half a minute: said once. Every message of the
                // last half minute is remembered, not just the previous one, so two messages taking turns can't
                // get around it.
                auto now = Clock::now();
                auto window_start = now - std::chrono::seconds(DUPLICATE_WINDOW_SECONDS);
                while (!caller->recent_texts.empty() && caller->recent_texts.front().second < window_start) caller->recent_texts.pop_front();
                for (const auto& earlier : caller->recent_texts) {
                    if (is_ask) break;       // a question may be asked again; only /say repeats are dropped
                    if (earlier.first == text) {
                        return finish(caller_name, request.path, "dropped: repeat", text, {200, {{"ok", true}, {"queued", false}, {"duplicate", true}}});
                    }
                }

                // Rate limits: the last minute of accepted messages, per caller and all callers together.
                auto minute_ago = now - std::chrono::seconds(60);
                while (!caller->accepted.empty() && caller->accepted.front() < minute_ago) caller->accepted.pop_front();
                while (!global_accepted.empty() && global_accepted.front() < minute_ago) global_accepted.pop_front();
                if (static_cast<int>(caller->accepted.size()) >= caller->max_per_minute || static_cast<int>(global_accepted.size()) >= GLOBAL_MAX_PER_MINUTE) {
                    return finish(caller_name, request.path, "refused: rate limit", text, error_response(429, "too many messages this minute"));
                }

                caller->accepted.push_back(now);
                global_accepted.push_back(now);
                if (!is_ask) caller->recent_texts.emplace_back(text, now);

                if (!is_ask) {
                    link.send_event("Message from " + caller_name + " (a program, not the user): " + text);
                    return finish(caller_name, request.path, "queued", text, {200, {{"ok", true}, {"queued", true}}});
                }

                // /ask: the message carries a request id and tells olli how to answer. The HTTP call is held open
                // (hold_request_id) until olli calls reply_to_outside with that id, or the time runs out.
                std::string request_id = "r" + new_request_id();
                link.send_event("Message from " + caller_name + " (a program, not the user), request " + request_id + ": " + text
                                + ". When you have done what it asks, call the tool reply_to_outside with request_id " + request_id
                                + " and one plain sentence saying what you did or found. If you cannot do it, say so in that sentence.");
                pending_asks[request_id] = {caller_name, connection_fd, now + std::chrono::seconds(ask_timeout_seconds)};
                RESPONSE held;
                held.hold_request_id = request_id;
                return finish(caller_name, request.path, "asked " + request_id, text, held);
            }

            // olli called reply_to_outside. True if a /ask with that id was waiting (its answer is then ready to send);
            // otherwise problem says why, for olli's model to read.
            bool take_reply(const std::string& request_id_in, const std::string& text_in, std::string& problem)
            {
                std::string request_id = lower(trim(request_id_in));
                auto found = pending_asks.find(request_id);
                if (found == pending_asks.end()) {
                    problem = "No outside request with that id is waiting. It may have timed out, or the id was not copied exactly.";
                    return false;
                }
                std::string text = one_line(text_in);
                if (text.size() > MAX_REPLY_CHARS) text = text.substr(0, MAX_REPLY_CHARS);
                if (text.empty()) {
                    problem = "The reply text was empty. Call reply_to_outside again with one sentence.";
                    return false;
                }
                log_line(found->second.caller, "/ask", "replied " + request_id, text);
                completed.push_back({found->second.fd, {200, {{"ok", true}, {"request_id", request_id}, {"reply", text}}, ""}});
                pending_asks.erase(found);
                return true;
            }

            // Once a tick: answers /ask calls olli did not answer in time.
            void sweep()
            {
                auto now = Clock::now();
                for (auto it = pending_asks.begin(); it != pending_asks.end();) {
                    if (now >= it->second.deadline) {
                        log_line(it->second.caller, "/ask", "no reply " + it->first, "");
                        completed.push_back({it->second.fd, {504, {{"ok", false}, {"request_id", it->first}, {"error", "olli did not reply in time"}}, ""}});
                        it = pending_asks.erase(it);
                    } else {
                        ++it;
                    }
                }
            }

            // The HTTP client went away while its /ask was waiting: nothing is left to answer.
            void cancel_fd(int fd)
            {
                for (auto it = pending_asks.begin(); it != pending_asks.end();) {
                    if (it->second.fd == fd) {
                        log_line(it->second.caller, "/ask", "caller gave up " + it->first, "");
                        it = pending_asks.erase(it);
                    } else {
                        ++it;
                    }
                }
            }

            void fail_all_pending(const std::string& reason)
            {
                for (auto& [request_id, ask] : pending_asks) {
                    log_line(ask.caller, "/ask", "failed " + request_id + ": " + reason, "");
                    completed.push_back({ask.fd, {503, {{"ok", false}, {"request_id", request_id}, {"error", reason}}, ""}});
                }
                pending_asks.clear();
            }

            // Answers ready to go out on their held connections.
            std::vector<COMPLETED_ASK> take_completed()
            {
                std::vector<COMPLETED_ASK> out;
                out.swap(completed);
                return out;
            }

        private:
            // Every answer goes through here so every call, accepted or refused, leaves one line in the log.
            RESPONSE finish(const std::string& caller, const std::string& call, const std::string& result, const std::string& text, RESPONSE response)
            {
                log_line(caller, call, result, text);
                return response;
            }

            void log_line(const std::string& caller, const std::string& call, const std::string& result, const std::string& text)
            {
                std::string line = now_text() + "  " + caller + "  " + call + "  " + result;
                if (!text.empty()) line += "  \"" + text.substr(0, LOG_TEXT_CHARS) + (text.size() > LOG_TEXT_CHARS ? "..." : "") + "\"";
                say(line);
                if (active) {
                    std::ofstream file(log_path(profile_dir), std::ios::app);
                    file << line << "\n";
                }
            }

            // Six hex characters from the kernel's random bytes; short enough for a model to copy exactly.
            static std::string new_request_id()
            {
                std::string key;
                if (!make_key(key)) return "000000";
                return key.substr(0, 6);
            }

            OLLI_LINK& link;
            int ask_timeout_seconds;
            std::map<std::string, PENDING_ASK> pending_asks;
            std::vector<COMPLETED_ASK> completed;
            bool active = false;
            fs::path profile_dir;
            std::string profile_label;
            SETTINGS settings;
            std::deque<Clock::time_point> global_accepted;
    };

    // ---- the loop ------------------------------------------------------------------------------------------------

    struct OPTIONS
    {
        std::string host = "127.0.0.1";
        std::string profile;                 // --profile NAME: use ~/olli_files_NAME no matter what olli says
        bool profile_given = false;
        std::string dir_override;            // --dir PATH: use this folder (for tests)
        int olli_port = OLLI_TOOL_PORT;
        int ask_timeout = DEFAULT_ASK_TIMEOUT_SECONDS;   // --ask-timeout N: seconds /ask waits for olli's reply_to_outside
        int port = DEFAULT_PORT;
        std::string new_caller;
    };

    void print_usage(const char* argv0)
    {
        std::string prog = argv0;
        auto slash = prog.find_last_of('/');
        if (slash != std::string::npos) prog = prog.substr(slash + 1);
        std::cout << "Usage: " << prog << " [host] [--port N] [--profile NAME] [--new-caller NAME] [-h|--help]\n\n"
                     "  host              IP address of the machine running olli (default 127.0.0.1).\n"
                     "  --port N          Port outside programs call (default " << DEFAULT_PORT << ", loopback only).\n"
                     "  --profile NAME    Use ~/olli_files_NAME/ no matter which profile olli names.\n"
                     "                    Without it the door stays closed until olli's identity names one.\n"
                     "  --new-caller NAME Make a key file and config entry for a caller, then exit.\n"
                     "                    Needs --profile (or --dir). The key is saved in the profile folder, never printed.\n"
                     "  --dir PATH        Use this folder as the profile folder (for tests).\n"
                     "  --olli-port N     Dial olli on this port instead of " << OLLI_TOOL_PORT << " (for tests).\n"
                     "  --ask-timeout N   Seconds a POST /ask waits for olli's answer (default " << DEFAULT_ASK_TIMEOUT_SECONDS << ").\n"
                     "  -h, --help        Show this help and exit.\n";
    }

    int open_listener(int port)
    {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<uint16_t>(port));
        inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);       // loopback only
        if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(fd, 8) != 0) {
            close(fd);
            return -1;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        return fd;
    }

    // What olli's identity names, or "" for the shared default profile. Ignores a value it won't use as a folder.
    bool identity_profile(const json& message, std::string& name)
    {
        if (!message.contains("name") || !message["name"].is_string()) return false;
        name = message["name"].get<std::string>();
        return plain_name_ok(name, true);
    }
}

int main(int argc, char* argv[])
{
    OPTIONS options;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") { print_usage(argv[0]); return 0; }
        else if (arg == "--port" && i + 1 < argc) { options.port = std::atoi(argv[++i]); }
        else if (arg == "--profile" && i + 1 < argc) { options.profile = argv[++i]; options.profile_given = true; }
        else if (arg == "--dir" && i + 1 < argc) { options.dir_override = argv[++i]; }
        else if (arg == "--olli-port" && i + 1 < argc) { options.olli_port = std::atoi(argv[++i]); }
        else if (arg == "--ask-timeout" && i + 1 < argc) { options.ask_timeout = std::max(1, std::atoi(argv[++i])); }
        else if (arg == "--new-caller" && i + 1 < argc) { options.new_caller = argv[++i]; }
        else if (!arg.empty() && arg[0] != '-') { options.host = arg; }
        else { std::cerr << "Unknown option: " << arg << "\n\n"; print_usage(argv[0]); return 1; }
    }

    // The folder when it is fixed from the start; empty when it will come from olli's identity.
    fs::path pinned_dir;
    std::string pinned_label;
    if (!options.dir_override.empty()) {
        pinned_dir = options.dir_override;
        pinned_label = options.dir_override;
    } else if (options.profile_given) {
        if (!plain_name_ok(options.profile, false)) {
            std::cerr << "A profile name may only use letters, digits, '_' and '-'.\n";
            return 1;
        }
        pinned_dir = profile_dir_for_name(options.profile);
        pinned_label = options.profile;
    }

    if (!options.new_caller.empty()) {
        if (pinned_dir.empty()) {
            std::cerr << "--new-caller needs --profile NAME (or --dir PATH).\n";
            return 1;
        }
        return add_caller(pinned_dir, options.new_caller);
    }

    in_addr host_addr{};
    if (inet_pton(AF_INET, options.host.c_str(), &host_addr) != 1) {
        std::cerr << "Not a valid IPv4 address: " << options.host << "\n\n";
        print_usage(argv[0]);
        return 1;
    }

    OLLI_LINK link(options.host, host_addr, make_register_message(), options.olli_port);
    if (link.is_duplicate_instance()) {
        std::cerr << "Another outside_ai is already running.\n";
        return 1;
    }

    int listen_fd = open_listener(options.port);
    if (listen_fd < 0) {
        std::cerr << "outside_ai: could not listen on 127.0.0.1:" << options.port << " (is something else using it?)\n";
        return 1;
    }
    say("listening on 127.0.0.1:" + std::to_string(options.port) + " (loopback only)");

    DOOR door(link, options.ask_timeout);
    if (!pinned_dir.empty()) door.activate(pinned_dir, pinned_label);

    std::vector<CONNECTION> connections;
    std::string last_status;

    while (true) {
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 200000;

        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(listen_fd, &read_fds);
        int max_fd = listen_fd;
        if (link.fd() >= 0) {
            FD_SET(link.fd(), &read_fds);
            max_fd = std::max(max_fd, link.fd());
        }
        for (const auto& connection : connections) {
            FD_SET(connection.fd, &read_fds);
            max_fd = std::max(max_fd, connection.fd);
        }

        int ready = select(max_fd + 1, &read_fds, nullptr, nullptr, &tv);

        // ---- olli ----
        bool link_readable = link.fd() >= 0 && ready > 0 && FD_ISSET(link.fd(), &read_fds);
        link.service(link_readable);
        if (!link.status().empty() && link.status() != last_status) {
            last_status = link.status();
            say(last_status);
        }

        json message;
        while (link.next_message(message)) {
            std::string type = message.value("type", "");
            if (type == "identity" && pinned_dir.empty()) {
                std::string name;
                if (identity_profile(message, name)) door.activate(profile_dir_for_name(name), name.empty() ? "(shared default)" : name);
                else say("olli sent a profile name this tool will not use - ignoring it");
            } else if (type == "call") {
                std::string call_id = message.value("call_id", "");
                std::string tool_name = message.value("name", "");
                if (tool_name == "get_outside_requests") {
                    link.send_result(call_id, door.recent_requests());
                } else if (tool_name == "reply_to_outside") {
                    json arguments = message.value("arguments", json::object());
                    std::string request_id = arguments.is_object() && arguments.value("request_id", json("")).is_string() ? arguments.value("request_id", "") : "";
                    std::string text = arguments.is_object() && arguments.value("text", json("")).is_string() ? arguments.value("text", "") : "";
                    std::string problem;
                    if (door.take_reply(request_id, text, problem)) link.send_result(call_id, "Delivered. Nothing more to do - do not repeat the answer.");
                    else link.send_error(call_id, problem);
                } else {
                    link.send_error(call_id, "Unknown tool name: " + tool_name);
                }
            }
        }
        // A dropped olli connection closes the door until olli says who it is again (unless the folder was fixed).
        if (link.consume_disconnected()) {
            door.fail_all_pending("olli disconnected before it answered");
            if (pinned_dir.empty()) door.deactivate();
        }
        door.sweep();

        // ---- new HTTP connections ----
        if (ready > 0 && FD_ISSET(listen_fd, &read_fds)) {
            while (true) {
                int client = accept(listen_fd, nullptr, nullptr);
                if (client < 0) break;
                if (connections.size() >= MAX_CONNECTIONS) {
                    close(client);
                    continue;
                }
                fcntl(client, F_SETFL, fcntl(client, F_GETFL, 0) | O_NONBLOCK);
                connections.push_back({client, "", Clock::now()});
            }
        }

        // ---- open HTTP connections: read, answer when a whole request is in, drop the slow ones ----
        for (size_t i = 0; i < connections.size();) {
            CONNECTION& connection = connections[i];
            bool finished = false;

            if (ready > 0 && FD_ISSET(connection.fd, &read_fds)) {
                char chunk[2048];
                ssize_t n = recv(connection.fd, chunk, sizeof(chunk), 0);
                if (n > 0) {
                    connection.buffer.append(chunk, static_cast<size_t>(n));
                    REQUEST request;
                    PARSE result = parse_request(connection.buffer, request);
                    if (result == PARSE::DONE) {
                        RESPONSE answer = door.handle(request, connection.fd);
                        if (!answer.hold_request_id.empty()) {
                            connection.held = true;      // a /ask: answered later, when olli calls reply_to_outside
                        } else {
                            send_response(connection.fd, answer);
                            finished = true;
                        }
                    } else if (result == PARSE::TOO_BIG) {
                        send_response(connection.fd, error_response(413, "request too large"));
                        finished = true;
                    } else if (result == PARSE::BAD) {
                        send_response(connection.fd, error_response(400, "could not read the request"));
                        finished = true;
                    }
                } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    finished = true;          // the client closed or the socket failed
                    if (connection.held) door.cancel_fd(connection.fd);
                }
            }
            if (!finished && !connection.held && Clock::now() - connection.started > std::chrono::seconds(CONNECTION_TIMEOUT_SECONDS)) {
                finished = true;
            }

            if (finished) {
                close(connection.fd);
                connections.erase(connections.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }

        // ---- answers for /ask calls that have been waiting ----
        for (const auto& done : door.take_completed()) {
            for (size_t i = 0; i < connections.size(); ++i) {
                if (connections[i].fd == done.fd && connections[i].held) {      // skip one whose client already left
                    send_response(done.fd, done.response);
                    close(done.fd);
                    connections.erase(connections.begin() + static_cast<std::ptrdiff_t>(i));
                    break;
                }
            }
        }
    }
}
