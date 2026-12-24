#ifndef tools_cpp
#define tools_cpp

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <regex>
#include <thread>

#include <curl/curl.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <cstdint>
#include <cstring>

#include "tools.h"
#include "ai_root.h"
#include "user_io.h"
#include "io_worker.h"
#include "tool_worker.h"
#include "tools_task_script.h"
#include "helper_olli.h"
#include "profile_settings.h"
#include "health.h"

void add_tool(json& tools, const std::string& name, const std::string& description, json parameters)
{
    tools.push_back({
        {"type", "function"},
        {"function", {
            {"name", name},
            {"description", description},
            {"parameters", parameters.empty() ? json({{"type", "object"}, {"properties", json::object()}}) : parameters}
        }}
    });
}

// No per-instance setup needed - part of the common tool interface (see the note in tools.h).
void TOOL_SET_THINKING_MODE::configure(ai_root&) {}

void TOOL_SET_THINKING_MODE::register_tool(ai_root&, json& tools) {
    tool_functions.clear();

    json set_thinking_params = {
        {"type", "object"},
        {"properties", {
            {"enabled", {
                {"type", "boolean"},
                {"description", "Set to true to enable thinking mode, false to disable it"}
            }}
        }},
        {"required", {"enabled"}}
    };

    tool_functions.push_back("set_thinking_mode");
    add_tool(tools, "set_thinking_mode", "Enables or disables the internal reasoning/thinking process for the model", set_thinking_params);

    json set_backend_params = {
        {"type", "object"},
        {"properties", {
            {"backend", {
                {"type", "string"},
                {"enum", json::array({"ollama", "gemini"})},
                {"description", "'ollama' is the local model on this computer, 'gemini' is Google's online model"}
            }}
        }},
        {"required", {"backend"}}
    };

    tool_functions.push_back("set_ai_backend");
    add_tool(tools, "set_ai_backend", "Switches which AI model you run on, until olli restarts. Use only when the user asks to switch.", set_backend_params);

    tool_functions.push_back("get_ai_status");
    add_tool(tools, "get_ai_status", "Reports which AI model you are running on and how it is doing. Use it when the user asks which model or AI you are, or how the model is running; you cannot know this without it.", json::object());
}

void TOOL_SET_THINKING_MODE::handle_tool(ai_root& chat, COMMS&, const std::string& name, const json& args, const std::string& tc_id) {
    if (name == "set_thinking_mode") {
        if (args.contains("enabled") && args["enabled"].is_boolean()) {
            chat.PROPS.use_thinking = args["enabled"].get<bool>();

            std::string state_str = chat.PROPS.use_thinking ? "ENABLED" : "DISABLED";

            chat.log("[System (set_thinking_mode)]: " + state_str + "\n");

            chat.send_tool_result(tc_id, "Thinking mode has been successfully " + state_str);
        } else {
            std::string error_msg = "Error: Missing or invalid 'enabled' boolean argument.";
            std::cerr << "[System] " << error_msg << std::endl;
            chat.send_tool_result(tc_id, error_msg);
        }
    }
    else {
        std::string error_msg = "Error: Tool '" + name + "' not recognized by TOOL_SET_THINKING_MODE.";
        std::cerr << "[System] " << error_msg << std::endl;
        chat.send_tool_result(tc_id, error_msg);
    }
}

bool TOOL_SET_THINKING_MODE::check(IO_WORKER_CLASS&, ai_root& chat, CLASS_SYSTEM* system, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const ToolCall& tc) {
    if (tc.name == "get_ai_status") {
        std::string result = "Running now: " + chat.PROPS.backend + " (" + chat.PROPS.model + ").";

        if (system)
            result += " olli started on: " + std::string(system->setings_vars.ai_backend == "gemini" ? "gemini" : "ollama") + ".";

        if (chat.failover_time != 0)
            result += " Failover: Gemini failed at " + olli_health::format_time(chat.failover_time) + " and olli moved to the local model.";
        else
            result += " No failover since olli started.";

        const olli_health::ERROR_TOTALS errors = olli_health::error_totals();
        result += " Failed requests since olli started: Gemini " + std::to_string(errors.counts[static_cast<int>(olli_health::ERROR_KIND::GEMINI_REQUEST_FAILED)]) +
                  ", Ollama " + std::to_string(errors.counts[static_cast<int>(olli_health::ERROR_KIND::OLLAMA_REQUEST_FAILED)]) + ".";

        // For the local model: how much of it sits on the graphics card (Ollama's /api/ps).
        if (chat.PROPS.backend == "ollama") {
            httplib::Client cli(chat.PROPS.host, chat.PROPS.port);
            cli.set_read_timeout(5);
            auto res = cli.Get("/api/ps");
            if (res && res->status == 200) {
                const json loaded = json::parse(res->body, nullptr, false);
                if (loaded.is_object() && loaded.contains("models") && loaded["models"].is_array()) {
                    for (const auto& model : loaded["models"]) {
                        if (model.value("name", "") != chat.PROPS.model) continue;
                        const double size = model.value("size", 0.0);
                        if (size > 0.0)
                            result += " The local model is " + std::to_string(static_cast<int>(100.0 * model.value("size_vram", 0.0) / size + 0.5)) +
                                      "% on the graphics card (100 is normal, 0 means it is running slowly on the processor).";
                    }
                }
            }
        }

        chat.send_tool_result(tc.id, result);
        if (chat.debug_label == "chat")
            chat.integrate_tool_result(tool_worker, comms, "Answer the user's question about the AI model in one or two short sentences. Mention a failover, failed requests or the graphics card only if something is wrong or the user asked.", result);
        return true;
    }

    if (tc.name == "set_ai_backend") {
        std::string wanted;
        if (tc.arguments.is_object() && tc.arguments.contains("backend") && tc.arguments["backend"].is_string())
            wanted = tc.arguments["backend"].get<std::string>();

        // Only the main chat: second-guess and task copies have tools too, and must not change this.
        const bool main_chat = (chat.debug_label == "chat");
        std::string result;
        if (!main_chat)
            result = "Not switched: only the main conversation can change the AI model.";
        else if (wanted != "ollama" && wanted != "gemini")
            result = "Not switched: backend must be 'ollama' or 'gemini'.";
        else if (wanted == "gemini" && !std::getenv("GEMINI_API_KEY") && profile_settings::gemini_key(chat.PROPS.OLLI_DIRECTORY).empty() && !std::filesystem::exists(chat.PROPS.OLLI_DIRECTORY / "gemini_key.txt"))
            result = "Not switched: there is no Gemini API key.";
        else {
            chat.use_backend(wanted);
            result = "Switched. You are now running on " + wanted + " (" + chat.PROPS.model + ").";
        }

        chat.send_tool_result(tc.id, result);
        // The reply to this already comes from the new model.
        if (main_chat) chat.integrate_tool_result(tool_worker, comms, "In one short sentence, tell the user whether the AI model was switched and which one is answering now.", result);
        return true;
    }

    if (tc.name != "set_thinking_mode")
        return false;

    chat.log("[System] Tool call received: " + tc.name + "\n");

    handle_tool(chat, comms, tc.name, tc.arguments, tc.id);

    return true;
}

// No periodic work needed - part of the common tool interface (see the note in tools.h).
void TOOL_SET_THINKING_MODE::monitor_tool(ai_root&, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS*, COMMS&) {}

// ---

// TOOL_TIMER used to live here - moved to tools/clock/clock.cpp as a
// remote tool (set_timer/check_timer, alongside get_clock_time) so it runs
// independently of olli's own process/restart lifecycle, same reasoning as
// get_clock_time's own move. See PROTOCOL.md's `event` message type for how
// expiry alerts reach olli now (TOOL_REMOTE::monitor_tool(), same
// integrate_tool_result() path this used to call directly).

// TOOL_HUE used to live here - moved to tools/hue/hue.cpp as a remote tool
// (set_hue_light/list_hue_lights/manage_hue_scenes, same names/arguments,
// same HUE_LIGHT_CLASS bridge logic) so it runs independently of olli's own
// process/restart lifecycle, same reasoning as TOOL_TIMER's own move above.

// ----


// No per-instance setup needed - part of the common tool interface (see the note in tools.h).
void TOOL_WEB_SEARCH::configure(ai_root& chat) {
    apiKey = chat.PROPS.web_search_api_key;
}

// One linear pass, no std::regex. The old version used std::regex with
// "[\s\S]*?" for the script/style blocks, and libstdc++'s regex matches
// recursively - one stack frame per character - so a big inline script in a
// real page (weather.com, 2026-11-19) recursed ~190,000 frames deep and
// overflowed the main thread's 8 MB stack (SIGSEGV, no backtrace). Same
// result as before: script/style blocks and tags become one space, runs of
// whitespace collapse to one space, an unclosed block/tag is left as it was.
std::string TOOL_WEB_SEARCH::strip_html_tags(std::string html) {
    const size_t n = html.size();

    // Lower-cased copy only for finding the closing tags case-insensitively.
    std::string lower(n, '\0');
    for (size_t k = 0; k < n; ++k) {
        char c = html[k];
        lower[k] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    }

    std::string out;
    out.reserve(n);
    auto push_space = [&out]() {
        if (out.empty() || out.back() != ' ') out.push_back(' ');
    };

    // Once a search for a closer has failed it can never succeed later in
    // the page, so remember it (keeps the whole pass linear).
    bool no_script_close = false, no_style_close = false, no_more_gt = false;

    size_t i = 0;
    while (i < n) {
        char c = html[i];

        if (c == '<') {
            // <script ...> ... </script>  and  <style ...> ... </style>
            bool handled = false;
            for (int which = 0; which < 2 && !handled; ++which) {
                const char* name  = (which == 0) ? "script" : "style";
                const char* close = (which == 0) ? "</script>" : "</style>";
                size_t name_len   = (which == 0) ? 6 : 5;
                bool& no_close    = (which == 0) ? no_script_close : no_style_close;

                if (no_close || lower.compare(i + 1, name_len, name) != 0) continue;

                size_t gt = html.find('>', i + 1 + name_len);
                if (gt == std::string::npos) continue;
                size_t end = lower.find(close, gt + 1);
                if (end == std::string::npos) { no_close = true; continue; }

                push_space();
                i = end + std::char_traits<char>::length(close);
                handled = true;
            }
            if (handled) continue;

            // Any other tag: <...>
            if (!no_more_gt) {
                size_t gt = html.find('>', i + 1);
                if (gt == std::string::npos) no_more_gt = true;
                else { push_space(); i = gt + 1; continue; }
            }
            out.push_back(c);
            ++i;
            continue;
        }

        if (c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r') push_space();
        else out.push_back(c);
        ++i;
    }

    return out;
}

// ---- fetch_website_content lock-down (2026-11-19) ----
// fetch_website_content lets the MODEL pick the URL, and text on a page or a
// search result it just read can try to steer it. Without limits libcurl would
// read file:///... (this machine's own files, including the API keys in the
// profile), talk to localhost (Ollama, olli's web interface, the other tools)
// or to the LAN (router, Hue bridge), follow endless redirects and buffer a
// page of any size. So a "locked down" fetch (curl_get's last parameter):
//   - only http and https, also for redirects
//   - refuses to connect to anything that is not a public internet address,
//     checked on the address curl is about to connect to (not the URL text), so
//     IP literals, host names that resolve to a private address and redirects
//     to either are all covered
//   - at most 5 redirects
//   - keeps at most 2 MB of a page; the rest is discarded, not buffered
// Same address rules as tools/subcon/internal_tools.cpp (its copy of this tool).
// Not covered: an http(s)_proxy environment variable - the connection then goes
// to the proxy, which is refused here like any private address (fails safe).
namespace {
    constexpr size_t FETCH_DOWNLOAD_MAX_BYTES = 2 * 1024 * 1024;
    constexpr long   FETCH_MAX_REDIRECTS = 5;

    size_t capped_write_callback(void* contents, size_t size, size_t nmemb, void* userp) {
        std::string* body = static_cast<std::string*>(userp);
        size_t n = size * nmemb;
        if (body->size() < FETCH_DOWNLOAD_MAX_BYTES)
            body->append(static_cast<const char*>(contents), std::min(n, FETCH_DOWNLOAD_MAX_BYTES - body->size()));
        return n; // always "consumed", so an oversized page is discarded rather than failing the transfer
    }

    bool is_public_ipv4(uint32_t a) {   // host byte order
        const uint32_t b1 = a >> 24, b2 = (a >> 16) & 0xff;
        if (b1 == 0 || b1 == 10 || b1 == 127) return false;     // "this" network, private, loopback
        if (b1 == 100 && b2 >= 64 && b2 <= 127) return false;   // CGNAT (also Tailscale)
        if (b1 == 169 && b2 == 254) return false;               // link-local
        if (b1 == 172 && b2 >= 16 && b2 <= 31) return false;    // private
        if (b1 == 192 && b2 == 168) return false;               // private
        if (b1 >= 224) return false;                            // multicast, reserved, broadcast
        return true;
    }

    bool is_public_address(const sockaddr* sa) {
        if (sa->sa_family == AF_INET)
            return is_public_ipv4(ntohl(reinterpret_cast<const sockaddr_in*>(sa)->sin_addr.s_addr));
        if (sa->sa_family == AF_INET6) {
            const unsigned char* p = reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr.s6_addr;
            // IPv4 hidden inside an IPv6 address (::ffff:a.b.c.d mapped, 64:ff9b::a.b.c.d NAT64):
            // judge the IPv4 part by the IPv4 rules.
            static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
            static const unsigned char nat64[12] = {0, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0};
            if (std::memcmp(p, mapped, 12) == 0 || std::memcmp(p, nat64, 12) == 0)
                return is_public_ipv4((uint32_t(p[12]) << 24) | (uint32_t(p[13]) << 16) | (uint32_t(p[14]) << 8) | p[15]);
            static const unsigned char zero[16] = {0};
            if (std::memcmp(p, zero, 16) == 0) return false;          // ::
            static const unsigned char loop[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
            if (std::memcmp(p, loop, 16) == 0) return false;          // ::1
            if ((p[0] & 0xfe) == 0xfc) return false;                  // fc00::/7 unique local
            if (p[0] == 0xfe && (p[1] & 0xc0) == 0x80) return false;  // fe80::/10 link-local
            if (p[0] == 0xff) return false;                           // multicast
            return true;
        }
        return false; // anything else (e.g. a unix socket) is never a website
    }

    struct CONNECT_GUARD { bool refused = false; };

    curl_socket_t open_public_socket_only(void* clientp, curlsocktype purpose, struct curl_sockaddr* address) {
        if (purpose == CURLSOCKTYPE_IPCXN && !is_public_address(reinterpret_cast<const sockaddr*>(&address->addr))) {
            static_cast<CONNECT_GUARD*>(clientp)->refused = true;
            return CURL_SOCKET_BAD;
        }
        return socket(address->family, address->socktype, address->protocol);
    }
}

std::pair<bool, std::string> TOOL_WEB_SEARCH::curl_get(const std::string& url, long timeout_seconds, const std::string& user_agent, bool lock_down, bool fail_on_http_error) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        CURL* curl = curl_easy_init();
        if (!curl) return {false, "Error: Could not initialize libcurl."};

        std::string readBuffer;
        CONNECT_GUARD guard;
        char errbuf[CURL_ERROR_SIZE];
        errbuf[0] = '\0';

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, lock_down ? capped_write_callback : WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &readBuffer);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, CONNECT_TIMEOUT_SECONDS);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
        // A 404/500 page is a failure, not "page content": without this the server's error page
        // came back as a successful fetch and could be mistaken for the real article.
        if (fail_on_http_error) curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
        if (lock_down) {
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
            curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
            curl_easy_setopt(curl, CURLOPT_MAXREDIRS, FETCH_MAX_REDIRECTS);
            curl_easy_setopt(curl, CURLOPT_OPENSOCKETFUNCTION, open_public_socket_only);
            curl_easy_setopt(curl, CURLOPT_OPENSOCKETDATA, &guard);
        }
        if (!user_agent.empty())
            curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());

        CURLcode res = curl_easy_perform(curl);
        long http_status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_status);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK) return {true, readBuffer};
        if (res == CURLE_HTTP_RETURNED_ERROR)
            return {false, "Error: the website answered with an error (HTTP " + std::to_string(http_status) + "), so there is no page to read there."};
        if (guard.refused)
            return {false, "Error: that address is on a private or local network. This tool only reads public websites."};

        // Only a timeout gets a second attempt - a slow DNS/TLS/server
        // hiccup can easily resolve itself a moment later, but a bad
        // URL/connection-refused/host-not-found will just fail identically
        // again, so retrying those would only double the wait for nothing.
        if (res == CURLE_OPERATION_TIMEDOUT && attempt == 0) continue;

        std::string detail = errbuf[0] != '\0' ? std::string(": ") + errbuf : "";
        return {false, "Error: libcurl failed (" + std::string(curl_easy_strerror(res)) + ")" + detail};
    }

    return {false, "Error: libcurl failed (unreachable)."};
}

std::pair<bool, std::string> TOOL_WEB_SEARCH::perform_actual_search(const std::string& query, COMMS& comms) {
    CURL* escape_handle = curl_easy_init();
    if (!escape_handle) return {false, "Error: Could not initialize libcurl."};

    char* output = curl_easy_escape(escape_handle, query.c_str(), static_cast<int>(query.length()));
    std::string encodedQuery(output);
    curl_free(output);
    curl_easy_cleanup(escape_handle);

    std::string url = "https://serpapi.com/search.json?q=" + encodedQuery + "&api_key=" + apiKey;

    auto [ok, body] = curl_get(url, SEARCH_TIMEOUT_SECONDS);
    if (!ok) return {false, body};

    try {
        auto data = json::parse(body);

        if (data.contains("error")) {
            return {false, "Search API Error: " + data["error"].get<std::string>()};
        }

        std::string summary = "SEARCH_RESULTS_START\n";

        if (data.contains("organic_results") && data["organic_results"].is_array()) {
            int count = 0;
            for (auto& item : data["organic_results"]) {
                if (count++ >= 3) break;
                std::string link = item.value("link", "");
                std::string title = item.value("title", "No Title");

                summary += "RESULT_ITEM:\n";
                summary += "[TITLE]: " + title + "\n";
                summary += "[SNIPPET]: " + item.value("snippet", "No description") + "\n";
                summary += "[SOURCE_URL]: " + link + "\n\n";

                if (!link.empty())
                {
                    std::lock_guard<std::mutex> lock(output_buffer_mutex);
                    comms.TOOL_ATTACHMENTS.emplace_back("link", title, link);
                }
            }
        } else {
            summary = "No specific snippets found.";
        }
        summary += "SEARCH_RESULTS_END";
        return {true, summary};
    } catch (const std::exception& e) {
        return {false, "Error: Failed to parse search engine response: " + std::string(e.what())};
    }
}

std::pair<bool, std::string> TOOL_WEB_SEARCH::fetch_url_content(const std::string& url, COMMS& comms) {
    auto [ok, body] = curl_get(url, FETCH_TIMEOUT_SECONDS, "Mozilla/5.0 (Windows NT 10.0; Win64; x64)", true, true);
    if (!ok) return {false, body};

    {
        std::lock_guard<std::mutex> lock(output_buffer_mutex);
        comms.TOOL_ATTACHMENTS.emplace_back("link", url, url);
    }

    // Strip HTML noise so the model isn't parsing markup as content
    std::string cleanText = strip_html_tags(body);

    if (cleanText.length() > 4000) return {true, cleanText.substr(0, 4000) + "... [truncated]"};
    return {true, cleanText};
}

void TOOL_WEB_SEARCH::register_tool(ai_root&, json& tools) {
    tool_functions.clear();

    // Told to the model via each tool's description so its final answer
    // doesn't dump a raw URL into the chat text - every link from this
    // tool is already surfaced separately (see COMMS::TOOL_ATTACHMENTS,
    // comms.h) and shown/opened through its own UI, not through anything
    // the model writes.
    std::string link_instruction = " Do not include the raw URL in your final answer - links are shown to the user separately. Refer to a source by name instead (e.g. \"according to weather.com\").";

    json search_params = {
        {"type", "object"},
        {"properties", {
            {"query", {{"type", "string"}, {"description", "The search terms." + link_instruction}}}
        }},
        {"required", {"query"}}
    };
    tool_functions.push_back("web_search");
    add_tool(tools, "web_search", "Searches the internet. Results include titles, snippets, and URLs. For weather use get_weather, and for the latest news headlines use get_news - not this.", search_params);

    json fetch_params = {
        {"type", "object"},
        {"properties", {
            {"url", {{"type", "string"}, {"description", "The URL to read content from." + link_instruction}}}
        }},
        {"required", {"url"}}
    };
    tool_functions.push_back("fetch_website_content");
    add_tool(tools, "fetch_website_content", "Reads the text from a specific URL for deep research. Use this to summarize an article.", fetch_params);
}

void TOOL_WEB_SEARCH::handle_tool(ai_root& chat, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const std::string& name, const json& args, const std::string& tc_id) {
    // integrate_tool_result()'s default framing ("report this real result...
    // without changing the facts") reads the same whether the tool
    // succeeded or not, so a plain curl/API error used to get relayed as if
    // it were a normal answer. This override tells the model plainly it
    // isn't real data, and trusts it to explain the raw error text (e.g.
    // "Timeout was reached") in its own words rather than us translating it.
    static const std::string failure_instruction =
        "This attempt did NOT succeed - it is an error, not real data. Tell "
        "the user plainly, in your own words, that it failed and what "
        "likely went wrong. Do not present this as a real answer to their "
        "question.";

    if (name == "web_search") {
        if (!args.contains("query")) {
            std::string err = "Error: Missing query.";
            chat.send_tool_result(tc_id, err);
            chat.integrate_tool_result(tool_worker, comms, failure_instruction, err);
            return;
        }
        std::string query = args.at("query").get<std::string>();
        auto [ok, result] = perform_actual_search(query, comms);

        chat.send_tool_result(tc_id, result);
        if (ok)
            chat.integrate_tool_result(tool_worker, comms, "", "Search results for '" + query + "': " + result);
        else
            chat.integrate_tool_result(tool_worker, comms, failure_instruction, "The web search for '" + query + "' failed: " + result);
    }
    else if (name == "fetch_website_content") {
        if (!args.contains("url")) {
            std::string err = "Error: Missing URL.";
            chat.send_tool_result(tc_id, err);
            chat.integrate_tool_result(tool_worker, comms, failure_instruction, err);
            return;
        }
        std::string url = args.at("url").get<std::string>();
        auto [ok, result] = fetch_url_content(url, comms);

        chat.send_tool_result(tc_id, "Cleaned Page Content from " + url + ":\n" + result);
        if (ok)
            chat.integrate_tool_result(tool_worker, comms, "", "I have fetched and processed the content from " + url + ". Here is the information retrieved: " + result);
        else
            chat.integrate_tool_result(tool_worker, comms, failure_instruction, "Fetching content from " + url + " failed: " + result);
    }
    else {
        chat.send_tool_result(tc_id, "Error: Unknown tool.");
    }
}

bool TOOL_WEB_SEARCH::check(IO_WORKER_CLASS&, ai_root& chat, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const ToolCall& tc) {
    if (tc.name != "web_search" && tc.name != "fetch_website_content")
        return false;

    chat.log("[System] Tool call received: " + tc.name + "\n");

    handle_tool(chat, tools_list, tool_worker, comms, tc.name, tc.arguments, tc.id);

    return true;
}

// No periodic work needed - part of the common tool interface (see the note in tools.h).
void TOOL_WEB_SEARCH::monitor_tool(ai_root&, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS*, COMMS&) {}

// ---- TOOL_REMEMBER ----

// A real calendar date written exactly YYYY-MM-DD. timegm() quietly rolls an
// impossible date over (Feb 30 -> Mar 2), so the result is compared back
// against what was asked for. 'out' has tm_wday filled in on success.
static bool parse_note_date(const std::string& text, std::tm& out)
{
    int year, month, day;
    char extra;
    if (text.size() != 10 || std::sscanf(text.c_str(), "%4d-%2d-%2d%c", &year, &month, &day, &extra) != 3)
        return false;

    std::tm asked{};
    asked.tm_year = year - 1900;
    asked.tm_mon = month - 1;
    asked.tm_mday = day;
    asked.tm_hour = 12;

    std::tm rolled = asked;
    if (timegm(&rolled) == -1)
        return false;
    if (rolled.tm_year != asked.tm_year || rolled.tm_mon != asked.tm_mon || rolled.tm_mday != asked.tm_mday)
        return false;

    out = rolled;
    return true;
}

// Exactly HH:MM, 24-hour.
static bool valid_note_time(const std::string& text)
{
    int hour, minute;
    char extra;
    return text.size() == 5 && std::sscanf(text.c_str(), "%2d:%2d%c", &hour, &minute, &extra) == 2
           && hour >= 0 && hour < 24 && minute >= 0 && minute < 60;
}

// Letters and digits only, lowercase, one '-' between words, at most 40
// characters - safe as part of a file name by construction (no '/', no '..').
static std::string note_slug(const std::string& text)
{
    std::string slug;
    for (char ch : text)
    {
        unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalnum(c))
            slug += static_cast<char>(std::tolower(c));
        else if (!slug.empty() && slug.back() != '-')
            slug += '-';
        if (slug.size() >= 40) break;
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug.empty() ? "note" : slug;
}

// Whether 'words' (what the user actually said) backs up the date the model
// wants to stamp on a note. Added after a live test where the model turned
// "remember his birthday is the 28th" into 1980-03-28, inventing the month
// and borrowing the year from a birth year mentioned earlier - even while its
// own context line said the month was not given. Wording alone did not stop
// it, so this is checked in code. A date passes if either:
//  - the words hold a relative date (today, tomorrow, next Tuesday, in 3
//    days ...), which the model had to work out from the clock; or
//  - the words hold all three parts of this date: the year, the day, and the
//    month (as a name like "June"/"Jun", or as a number).
// A rough check, not an airtight one: it only looks for the parts, not that
// they are written in a sensible order.
static bool note_date_backed_by(const std::string& words, const std::tm& date)
{
    std::vector<std::string> letters;
    std::vector<int> numbers;
    for (size_t i = 0; i < words.size(); )
    {
        unsigned char c = static_cast<unsigned char>(words[i]);
        size_t start = i;
        if (std::isalpha(c))
        {
            while (i < words.size() && std::isalpha(static_cast<unsigned char>(words[i]))) ++i;
            std::string word = words.substr(start, i - start);
            for (char& ch : word) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            letters.push_back(word);
        }
        else if (std::isdigit(c))
        {
            while (i < words.size() && std::isdigit(static_cast<unsigned char>(words[i]))) ++i;
            if (i - start <= 6) numbers.push_back(std::stoi(words.substr(start, i - start)));
        }
        else ++i;
    }

    static const char* relative[] = {"today", "tonight", "tomorrow", "yesterday", "next", "days", "weeks", "months",
                                     "monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"};
    for (const std::string& word : letters)
        for (const char* r : relative)
            if (word == r) return true;

    static const char* months[] = {"january", "february", "march", "april", "may", "june", "july",
                                   "august", "september", "october", "november", "december"};
    auto has_number = [&numbers](int n) { return std::find(numbers.begin(), numbers.end(), n) != numbers.end(); };

    bool has_year = has_number(date.tm_year + 1900);
    bool has_day = has_number(date.tm_mday);
    bool has_month = has_number(date.tm_mon + 1);
    std::string full = months[date.tm_mon];
    for (const std::string& word : letters)
        if (word == full || word == full.substr(0, 3) || (word == "sept" && date.tm_mon == 8)) has_month = true;

    return has_year && has_day && has_month;
}

// No per-instance setup beyond finding the folder.
void TOOL_REMEMBER::configure(ai_root& chat) {
    notes_dir = chat.PROPS.OLLI_DIRECTORY / "collection" / "Olli_Remembers";
}

void TOOL_REMEMBER::register_tool(ai_root&, json& tools) {
    tool_functions.clear();

    json params = {
        {"type", "object"},
        {"properties", {
            {"text", {{"type", "string"}, {"description", "What to remember, in the user's own words, as they said it. Do not summarize or shorten it."}}},
            {"context", {{"type", "string"}, {"description", "Optional but strongly encouraged. One or two plain sentences, in your own words, that make the note understandable on its own months from now: who or what it is about, with every 'he', 'she', 'it', 'that' replaced by the actual name or thing from the conversation, and any detail the user left out (such as a missing month) stated as not given. Only use what was really said in this conversation - never guess or invent."}}},
            {"title", {{"type", "string"}, {"description", "Optional. Two to five words naming the note, e.g. 'dentist appointment'."}}},
            {"about_date", {{"type", "string"}, {"description", "Optional. The calendar date the note is about (an appointment, a birthday), written YYYY-MM-DD. Include it ONLY for a note that is about a particular day, and only when the user gave a complete date (day, month and year) or a relative date such as 'next Tuesday' or 'tomorrow' - for a relative date, first get today's date from the clock tool (get_clock_time with format '%Y-%m-%d %A') and work out the calendar date. NEVER fill in a missing day, month or year yourself, and never borrow a year from somewhere else in the conversation (such as a birth year). A birthday given as only 'the 28th' or 'March 28' has no complete date: leave this out and put what is known in context instead. The user's words are kept in text anyway."}}},
            {"about_time", {{"type", "string"}, {"description", "Optional, only with about_date. The time of day the note is about, 24-hour HH:MM."}}}
        }},
        {"required", {"text"}}
    };

    tool_functions.push_back("remember_note");
    add_tool(tools, "remember_note",
        "Saves a note to remember for later. Use it ONLY when the user clearly and directly asks you to remember, note down "
        "or not let them forget something (an appointment, a birthday, a fact, an idea). Merely talking about dates, people "
        "or plans is NOT a request: do not save anything because a date or birthday came up in conversation. Never save your "
        "own replies, and never use this to correct, repeat or follow through on something you said earlier - only the "
        "user's own request to remember counts. If it is unclear whether they want something saved, ask them instead of "
        "saving. If what they want saved is unclear (who 'he' is, which month 'the 28th' is), ask before saving. When they "
        "do ask, call it, and never say it was saved without calling it. The time it was saved is stamped automatically. "
        "This only saves; to find notes again later, search the knowledge base.",
        params);
}

std::pair<bool, std::string> TOOL_REMEMBER::save_note(const std::string& text, const std::string& context, const std::string& title, const std::string& about_date_asked, const std::string& about_time_asked, const std::string& user_words) {
    // Local copies: an about_date the user's words don't back up is dropped
    // below (the note is still saved), not allowed to fail the whole save.
    std::string about_date = about_date_asked;
    std::string about_time = about_time_asked;
    std::string dropped_date_note;

    // Long enough for any real note; the limit is only here so a runaway
    // call can't fill the disk one file at a time.
    constexpr size_t MAX_NOTE_CHARACTERS = 5000;
    constexpr size_t MAX_CONTEXT_CHARACTERS = 1000;

    if (context.size() > MAX_CONTEXT_CHARACTERS)
        return {false, "Error: context is longer than " + std::to_string(MAX_CONTEXT_CHARACTERS) + " characters (keep it to a sentence or two), nothing was saved."};

    if (text.find_first_not_of(" \t\r\n") == std::string::npos)
        return {false, "Error: the note was empty, nothing was saved."};
    if (text.size() > MAX_NOTE_CHARACTERS)
        return {false, "Error: the note is longer than " + std::to_string(MAX_NOTE_CHARACTERS) + " characters, nothing was saved."};

    std::tm about_tm{};
    if (!about_date.empty() && !parse_note_date(about_date, about_tm))
        return {false, "Error: about_date '" + about_date + "' is not a real calendar date written YYYY-MM-DD, nothing was saved."};
    if (!about_time.empty() && about_date.empty())
        return {false, "Error: about_time was given without about_date, nothing was saved."};
    if (!about_time.empty() && !valid_note_time(about_time))
        return {false, "Error: about_time '" + about_time + "' is not a 24-hour HH:MM time, nothing was saved."};

    // A date the user's words do not back up (a guessed month or year, or a
    // plain fact that has no date at all, where the model stamped today's
    // date anyway) must not end up on the note - but it should not cost the
    // user the note either: a live test lost "oil can be 5w30 or 5w20" that
    // way. So the date is dropped and the result says so honestly.
    if (!about_date.empty() && !note_date_backed_by(user_words, about_tm))
    {
        dropped_date_note = " NOTE: the date '" + about_date + (about_time.empty() ? "" : " " + about_time) +
                            "' was NOT recorded - the user's words do not contain a whole date (year, month and day) or a relative one like 'tomorrow'. "
                            "The note was saved without a date. Do not tell the user it has a date.";
        about_date.clear();
        about_time.clear();
        about_tm = std::tm{};
    }

    // The title is only a label: when the model gave none, the first few
    // words of the note stand in.
    std::string label = title;
    if (label.find_first_not_of(" \t\r\n") == std::string::npos)
    {
        std::istringstream words(text);
        std::string word;
        for (int n = 0; n < 5 && (words >> word); ++n)
            label += (n ? " " : "") + word;
    }

    std::time_t now = std::time(nullptr);
    std::tm now_tm{};
    localtime_r(&now, &now_tm);
    char stamp[64], day_part[16], weekday[32];
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M (%A)", &now_tm);
    std::strftime(day_part, sizeof(day_part), "%Y-%m-%d_%H%M", &now_tm);
    std::strftime(weekday, sizeof(weekday), "%A", &now_tm);

    // The header lines are not just bookkeeping: a note can be a handful of
    // words, and a few words of context ("Remembered note", the day, the
    // weekday) give the search something to match besides the note itself.
    std::string content = "Remembered note: " + label + "\nSaved: " + stamp + "\n";
    if (!about_date.empty())
    {
        char about_weekday[32];
        std::strftime(about_weekday, sizeof(about_weekday), "%A", &about_tm);
        content += "About: " + about_date + (about_time.empty() ? "" : " " + about_time) + " (" + about_weekday + ")\n";
    }
    // olli's own words, labeled as such and kept apart from the user's, so
    // the note stays honest about which is which. One line: newlines in the
    // model's text would otherwise blur into the user's words below.
    if (context.find_first_not_of(" \t\r\n") != std::string::npos)
    {
        std::string one_line = context;
        for (char& ch : one_line)
            if (ch == '\n' || ch == '\r') ch = ' ';
        content += "Context (olli's wording): " + one_line + "\n";
    }
    content += "\n" + text + "\n";

    std::error_code ec;
    std::filesystem::create_directories(notes_dir, ec);
    if (ec)
        return {false, "Error: could not create the notes folder (" + ec.message() + "), nothing was saved."};

    // Two notes in the same minute with the same words get -2, -3, ...
    std::string base = std::string(day_part) + "_" + note_slug(label);
    std::filesystem::path file = notes_dir / (base + ".txt");
    for (int n = 2; std::filesystem::exists(file) && n < 100; ++n)
        file = notes_dir / (base + "-" + std::to_string(n) + ".txt");

    if (!write_file(file, content))
        return {false, "Error: the file could not be written, nothing was saved."};

    return {true, "Saved the note '" + label + "' as " + file.filename().string() + " in the Olli_Remembers collection. Saved at " + stamp +
                  (about_date.empty() ? "" : "; it is about " + about_date + (about_time.empty() ? "" : " " + about_time)) +
                  ". It will turn up in knowledge-base searches within about 10 minutes." + dropped_date_note};
}

void TOOL_REMEMBER::handle_tool(ai_root& chat, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const json& args, const std::string& tc_id) {
    // Same plain "this did not work" framing TOOL_WEB_SEARCH uses, so a
    // failed save is never told to the user as if it had been saved.
    static const std::string failure_instruction =
        "This attempt did NOT succeed - it is an error, not real data. Tell "
        "the user plainly, in your own words, that it failed and what "
        "likely went wrong. Do not present this as a real answer to their "
        "question.";

    // value() throws on a wrongly-typed field (a number where text belongs),
    // so each is read with an explicit type check instead.
    auto text_arg = [&args](const char* key) {
        return (args.contains(key) && args.at(key).is_string()) ? args.at(key).get<std::string>() : std::string();
    };

    // What the user really said: the note text plus their latest message in
    // this instance's own history. Deliberately not older messages - a year
    // mentioned earlier (a birth year) is exactly what got borrowed by mistake.
    std::string user_words = text_arg("text");
    size_t real_user = last_real_user_message(chat.history);
    if (real_user != std::string::npos) user_words += "\n" + chat.history[real_user].content;

    auto [ok, result] = save_note(text_arg("text"), text_arg("context"), text_arg("title"), text_arg("about_date"), text_arg("about_time"), user_words);

    chat.send_tool_result(tc_id, result);
    chat.integrate_tool_result(tool_worker, comms, ok ? "" : failure_instruction, result);
}

bool TOOL_REMEMBER::check(IO_WORKER_CLASS&, ai_root& chat, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const ToolCall& tc) {
    if (tc.name != "remember_note")
        return false;

    chat.log("[System] Tool call received: " + tc.name + "\n");

    handle_tool(chat, tool_worker, comms, tc.arguments, tc.id);

    return true;
}

// No periodic work needed - part of the common tool interface (see the note in tools.h).
void TOOL_REMEMBER::monitor_tool(ai_root&, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS*, COMMS&) {}


// ---- TOOL_QUICK_NOTE ----

// Writes one plain note file - the user's words and a save time stamped here,
// nothing else - into 'dir', named YYYY-MM-DD_HHMM_<first words>.txt. Kept as
// a small free function, separate from TOOL_QUICK_NOTE, because every
// "just save some text to a collection folder" tool wants exactly this (a
// journal entry tool is planned); a new one calls it with its own folder,
// header word and limit. remember_note does NOT use it - its save_note()
// (above) was left as it was. {true, what-was-saved} or {false, why-not}.
static std::pair<bool, std::string> save_simple_note(const std::filesystem::path& dir, const std::string& collection_name, const std::string& kind_label, const std::string& text, size_t max_characters)
{
    if (text.find_first_not_of(" \t\r\n") == std::string::npos)
        return {false, "Error: the note was empty, nothing was saved."};
    if (text.size() > max_characters)
        return {false, "Error: the note is longer than " + std::to_string(max_characters) + " characters, nothing was saved."};

    std::time_t now = std::time(nullptr);
    std::tm now_tm{};
    localtime_r(&now, &now_tm);
    char stamp[64], day_part[16];
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M (%A)", &now_tm);
    std::strftime(day_part, sizeof(day_part), "%Y-%m-%d_%H%M", &now_tm);

    // The first few words name the file (note_slug() keeps it file-name safe).
    std::string label;
    {
        std::istringstream words(text);
        std::string word;
        for (int n = 0; n < 5 && (words >> word); ++n)
            label += (n ? " " : "") + word;
    }

    // The two header lines give the search something to match besides a note
    // that may be only a few words long (same reason remember_note has them).
    std::string content = kind_label + "\nSaved: " + stamp + "\n\n" + text + "\n";

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec)
        return {false, "Error: could not create the notes folder (" + ec.message() + "), nothing was saved."};

    // Two notes in the same minute with the same first words get -2, -3, ...
    std::string base = std::string(day_part) + "_" + note_slug(label);
    std::filesystem::path file = dir / (base + ".txt");
    for (int n = 2; std::filesystem::exists(file, ec) && n < 100; ++n)
        file = dir / (base + "-" + std::to_string(n) + ".txt");

    if (!write_file(file, content))
        return {false, "Error: the file could not be written, nothing was saved."};

    return {true, "Saved the " + kind_label + " as " + file.filename().string() + " in the " + collection_name + " collection. Saved at " + stamp +
                  ". It will turn up in knowledge-base searches within about 10 minutes."};
}

void TOOL_QUICK_NOTE::configure(ai_root& chat) {
    notes_dir = chat.PROPS.OLLI_DIRECTORY / "collection" / "Olli_Quick_Notes";
}

void TOOL_QUICK_NOTE::register_tool(ai_root&, json& tools) {
    tool_functions.clear();

    json params = {
        {"type", "object"},
        {"properties", {
            {"text", {{"type", "string"}, {"description", "The complete note, in the user's own words, exactly as given - the whole pasted or dictated text from first word to last, headings included. Leave out only the request itself ('make a quick note that', 'jot down'). Never a title alone, never a summary, never shortened."}}}
        }},
        {"required", {"text"}}
    };

    tool_functions.push_back("quick_note");
    add_tool(tools, "quick_note",
        "Jots down a quick note, exactly as the user said it. Use it ONLY when the user clearly asks for a quick note, a "
        "fast note, or to jot something down (for example 'make a quick note that the pin code is 2416', 'make a fast "
        "note, I had a good time today'). It saves just the words and the time; there is no date, title or reminder. If "
        "the user wants to be reminded of something, or it is about a particular day (an appointment, a birthday), use "
        "remember_note instead. Merely mentioning a fact in conversation is NOT a request: never save anything the user "
        "did not ask you to note. Never save your own replies, and never use this to repeat or follow through on "
        "something you said earlier - only the user's own request counts. When the user pastes or dictates a long text, "
        "the text argument must contain ALL of it, from its first word to its last - never just its title or heading and "
        "never a summary; a note that cuts the text short is a failure. If it is unclear what they want noted, ask "
        "instead of saving. When they do ask, call it, and never say it was saved without calling it. The time is "
        "stamped automatically. This only saves; to find notes again later, search the knowledge base.",
        params);
}

void TOOL_QUICK_NOTE::handle_tool(ai_root& chat, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const json& args, const std::string& tc_id) {
    // Same plain "this did not work" framing remember_note and web_search use,
    // so a failed save is never told to the user as if it had been saved.
    static const std::string failure_instruction =
        "This attempt did NOT succeed - it is an error, not real data. Tell "
        "the user plainly, in your own words, that it failed and what "
        "likely went wrong. Do not present this as a real answer to their "
        "question.";

    // A wrongly-typed field (a number where text belongs) is read as empty,
    // not allowed to throw - the save then refuses it as an empty note.
    std::string text = (args.contains("text") && args.at("text").is_string()) ? args.at("text").get<std::string>() : std::string();

    // The model copies a long pasted text badly: with Ollama's repeat_penalty
    // (1.3) it avoids repeating tokens it just read, so a 4,000 character paste
    // came back as ~2,300 (or just a title), and wording in the tool
    // description could not fully stop it. Safety net: when the start of what
    // it passed is found in the user's latest message and the message goes on
    // for clearly more than that, save the message from that point on instead.
    // An ordinary short note is unaffected (the leftover is about as long as
    // the text itself).
    std::string user_message;
    size_t real_user = last_real_user_message(chat.history);
    if (real_user != std::string::npos) user_message = chat.history[real_user].content;

    // "save the following note about X:" with nothing after the colon has not
    // given the note yet - the model still saved the topic as the note (5 of 6
    // test runs, whatever the wording), so it is checked here. Refused with the
    // normal failure framing, which makes it ask for the text.
    {
        std::string trimmed = user_message;
        while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.pop_back();
        if (!trimmed.empty() && trimmed.back() == ':')
        {
            std::string result = "Error: the user's message ends at a colon with no text after it, so the note itself has not been given yet. Nothing was saved. Ask the user to send the text of the note.";
            chat.send_tool_result(tc_id, result);
            chat.integrate_tool_result(tool_worker, comms, failure_instruction, result);
            return;
        }
    }

    bool used_whole_message = false;
    {
        size_t start_length = std::min<size_t>(text.size(), 40);
        size_t at = (start_length >= 10) ? user_message.find(text.substr(0, start_length)) : std::string::npos;
        if (at != std::string::npos)
        {
            std::string rest = user_message.substr(at);
            while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.back()))) rest.pop_back();
            if (rest.size() > text.size() + text.size() / 4 + 100)
            {
                text = rest;
                used_whole_message = true;
            }
        }
    }

    constexpr size_t MAX_NOTE_CHARACTERS = 5000; // only here so a runaway call can't fill the disk
    auto [ok, result] = save_simple_note(notes_dir, "Olli_Quick_Notes", "Quick note", text, MAX_NOTE_CHARACTERS);
    if (ok && used_whole_message)
        result += " The text passed in was shorter than what the user sent, so the user's whole text was saved (" + std::to_string(text.size()) + " characters).";

    chat.send_tool_result(tc_id, result);
    chat.integrate_tool_result(tool_worker, comms, ok ? "" : failure_instruction, result);
}

bool TOOL_QUICK_NOTE::check(IO_WORKER_CLASS&, ai_root& chat, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const ToolCall& tc) {
    if (tc.name != "quick_note")
        return false;

    chat.log("[System] Tool call received: " + tc.name + "\n");

    handle_tool(chat, tool_worker, comms, tc.arguments, tc.id);

    return true;
}

// No periodic work needed - part of the common tool interface (see the note in tools.h).
void TOOL_QUICK_NOTE::monitor_tool(ai_root&, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS*, COMMS&) {}


void TOOL_DELEGATOR::configure(ai_root&) {}

void TOOL_DELEGATOR::register_tool(ai_root&, json& tools)
{
    tool_functions.clear();

    json delegate_params = {
        {"type", "object"},
        {"properties", {
            {"logic_prompt", {{"type", "string"}, {"description", "The raw creative prompt or logic problem to be processed."}}},
            {"specialized_persona", {{"type", "string"}, {"description", "The specific expertise required (e.g. 'Poe Stylist', 'C++ Architect')."}}},
            {"input_context", {{"type", "string"}, {"description", "Historical data or specific constraints for the specialist."}}}
        }},
        {"required", {"logic_prompt", "specialized_persona"}}
    };

    tool_functions.push_back("consult_expert");
    add_tool(tools, "consult_expert",
        "AUTHORIZED SYSTEM TOOL. Use this tool for all creative writing, stylistic imitation, "
        "and expert analysis. This tool invokes an internal reasoning sub-process. "
        "You have full permission to use this tool at any time.",
        delegate_params);
}

// A specialist calling consult_expert on a different persona to hand off a
// sub-problem is legitimate chaining (see delegation_depth's own comment,
// tools.h) - this just bounds how many levels deep that's allowed to nest,
// so a persona that keeps re-asking itself the same question (nothing else
// stops that) can't do it indefinitely. 3 allows a real short chain (e.g.
// persona A brings in B, which brings in C) while still catching a
// degenerate loop quickly rather than after 6+ wasted round-trips.
static constexpr int MAX_DELEGATION_DEPTH = 3;

void TOOL_DELEGATOR::handle_tool(IO_WORKER_CLASS& io_worker, ai_root& chat, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const std::string& name, const json& args, const std::string& tc_id)
{
    if (name != "consult_expert") return;

    if (!enable_delegation)
    {
        std::string err = "Error: The expert consultation module is currently disabled.";
        chat.send_tool_result(tc_id, err);
        chat.integrate_tool_result(tool_worker, comms, "", err);
        return;
    }

    if (delegation_depth >= MAX_DELEGATION_DEPTH)
    {
        std::string err = "Error: Delegation depth limit reached - answer directly instead of consulting another expert.";
        chat.send_tool_result(tc_id, err);
        chat.integrate_tool_result(tool_worker, comms, "", err);
        return;
    }

    std::string task = args["logic_prompt"];
    std::string specialty = args["specialized_persona"];
    std::string context = args.contains("input_context") ? args["input_context"].get<std::string>() : "";

    ++delegation_depth;

    comms.INPUT_FROM_SYSTEM.set("[Delegator] Invoking Specialist: [" + specialty + "]\n");
    io_worker.exchange(comms, tool_worker);

    // The sub-agent runs on its own background instance so it doesn't block
    // the main chat loop - see ai_root::spawn_background_task().
    // Shares the caller's own tools_list (not an empty one) - same
    // reasoning as TOOL_TASK_RUNNER's own handle_tool(): the specialist can
    // actually go do something under its persona's judgment, not just talk
    // about it.
    auto [instance, instance_comms] = chat.spawn_background_task();

    // Bright, distinct from both the main chat's white/grey and the
    // task-runner's cyan/yellow (comms.h's own defaults, and TOOL_TASK_
    // RUNNER::handle_tool() above) - pair indices 4/5 duplicated from
    // user_io.cpp's own PAIR_DELEGATOR_LLM/PAIR_DELEGATOR_USER (private to
    // that file), same "duplicated index, kept simple" tradeoff as the
    // task-runner's own colors make. Relies on user_io.cpp's matching
    // init_pair(4, COLOR_MAGENTA, -1)/init_pair(5, COLOR_GREEN, -1) calls
    // having actually run (guarded by ncurses_colors_available).
    instance_comms.INPUT_FROM_LLM_COLOR = COLOR_PAIR(4) | A_BOLD;  // bright magenta
    instance_comms.INPUT_FROM_USER_COLOR = COLOR_PAIR(5) | A_BOLD; // bright green

    instance.debug_label = "delegator:" + specialty;
    DEBUG_LOG_CLASS::instance().log_event(instance.debug_label, "instance created");

    std::string parent_thinking = chat.last_received.thinking;

    std::string system_prompt =
        "You are a specialized offline reasoning module. Persona: " + specialty + ".\n"
        "Goal: Provide high-quality, expert analysis or creative output.\n"
        "Be direct and technical.\n"
        "Your response will be relayed directly to the user as a final report.\n";

    if (!context.empty()) system_prompt += "Context: " + context + "\n";
    if (!parent_thinking.empty()) system_prompt += "Thoughts: " + parent_thinking + "\n";

    system_prompt += "\nRequest: " + task + "\n"
                        "Provide your expert response now. Do not include introductory pleasantries.";

    // Seeds the persona as the sub-agent's protected opening message - same
    // mechanism ai_root::open() (ai_root.cpp) already uses for every
    // instance, rather than hand-pushing a system Message onto history
    // directly (the old pre-open() approach).
    instance.AI_OPENING = system_prompt;
    instance.open(tools_list, chat.PROPS);

    // Set after open(), not before - the open(tools_list, Properties)
    // overload does PROPS = Properties first thing, so anything set on
    // instance.PROPS beforehand gets overwritten by chat.PROPS's own value.
    // Back on (was false) - integrate_tool_result() still narrates the raw
    // result back to the user afterward regardless, so this content does
    // show up twice, but now in two visually distinct colors (this
    // instance's own magenta/green vs. the main persona's white/grey) -
    // the live stream reads as "watch the specialist work," the final
    // narration as "here's the polished answer," rather than looking like
    // an accidental repeat the way it did when both were the same color.
    instance.PROPS.stream_output = true;

    instance_comms.INPUT_FROM_USER.set("Generate response.");

    // Run send() on its own thread instead of calling it directly here -
    // it's a blocking HTTP call, same pattern as TOOL_TASK_RUNNER's own
    // EXECUTE_COMMAND state and sidetrack.cpp's start_second_guess_call().
    instance.status.interrupt_signal = false;
    instance.is_processing = true;
    if (instance.chat_thread.joinable()) instance.chat_thread.join();
    instance.chat_thread = std::thread([&instance, tool_worker, &instance_comms]()
    {
        instance.send(tool_worker, instance_comms, "user");
        instance.is_processing = false;
    });

    // Waiting on the single call to finish - same completion check as
    // TOOL_TASK_RUNNER's own WAIT_RESPONSE state, just without the
    // multi-command script driving it (there's only ever one request here).
    bool response_finished = false;
    bool reply_cut_short = false;
    while (!response_finished && !reply_cut_short)
    {
        instance.process(io_worker, nullptr, tools_list, tool_worker, instance_comms);

        if (!instance.is_processing && instance.chat_thread.joinable())
        {
            instance.chat_thread.join();
        }

        response_finished = !instance.is_processing &&
                             instance.last_received.complete &&
                             instance.last_received.tool_calls.empty();

        // The request is over but the reply never finished: the stream ended
        // early, the request failed, or it was interrupted. "complete" will
        // never become true now, so without this the loop waited forever and
        // froze olli (2026-12-18, a Gemini reply stopped mid-sentence).
        reply_cut_short = !instance.is_processing && !instance.last_received.complete;

        io_worker.exchange(instance_comms, tool_worker);
    }

    std::string result = instance.last_received.response;

    if (result.empty() && !instance.last_received.thinking.empty())
    {
        result = instance.last_received.thinking;
        comms.INPUT_FROM_SYSTEM.set("[Delegator] Note: Main response empty, using data from thinking buffer.\n");
        io_worker.exchange(comms, tool_worker);
    }

    if (result.empty())
    {
        result = "The expert subroutine failed to return a response.";
    }
    else if (reply_cut_short)
    {
        result += "\n[The expert's reply was cut off here and is incomplete.]";
    }

    if (reply_cut_short)
    {
        comms.INPUT_FROM_SYSTEM.set("[Delegator] The specialist's reply was cut off.\n");
        io_worker.exchange(comms, tool_worker);
    }

    std::string final_report =
        "### [SYSTEM NOTIFICATION: TASK COMPLETE] ###\n"
        "Specialist: [" + specialty + "]\n"
        "Expert Data:\n" + result;

    chat.send_tool_result(tc_id, final_report);
    // The expert's text was already shown and spoken live as it was written (stream_output above), so the reply that
    // follows must not read it out a second time. Using the report in a tool call (saving it) is still allowed.
    chat.integrate_tool_result(tool_worker, comms,
        "The user has already seen and heard the expert's full report as it was written, so in your spoken reply do not repeat, quote or paraphrase it. "
        "Say one short sentence in persona that it is done, or answer only a specific question they asked about it. "
        "If the user asked you to save or use the report, do that with the tool as usual.",
        "The " + specialty + " expert has finished their analysis. Here is the report: " + result);

    // Cleared here, same reasoning as TOOL_TASK_RUNNER's own handle_tool():
    // ai_root::process()'s PART 2 (ai_root.cpp) checks this same
    // last_received.response, once per tick, to decide whether to relay a
    // background task's output to the main chat before erasing it from
    // chat.background_tasks - leaving it set would fire a second, redundant
    // narration of the report integrate_tool_result() above already gave.
    instance.last_received.complete = true;
    instance.last_received.response.clear();

    DEBUG_LOG_CLASS::instance().log_event(instance.debug_label, "instance closed");

    --delegation_depth;
}

bool TOOL_DELEGATOR::check(IO_WORKER_CLASS& io_worker, ai_root& chat, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const ToolCall& tc) {
    if (tc.name != "consult_expert")
        return false;

    handle_tool(io_worker, chat, tools_list, tool_worker, comms, tc.name, tc.arguments, tc.id);

    return true;
}

// No periodic work needed - part of the common tool interface (see the note in tools.h).
void TOOL_DELEGATOR::monitor_tool(ai_root&, CLASS_SYSTEM*, std::vector<std::unique_ptr<TOOL_BASE>>&, TOOL_WORKER_CLASS*, COMMS&) {}

// One short line for the system box: "[Tool] name (key=value, key=value)\n".
// Each value, and the arguments as a whole, are cut short (and line breaks
// turned into spaces) so a long note or paste can't flood the box. Cuts never
// land inside a multi-byte character - the box text is later dumped to JSON
// for the web page, which rejects invalid UTF-8.
static std::string tool_call_box_line(const ToolCall& tc)
{
    constexpr size_t MAX_VALUE_BYTES = 60;
    constexpr size_t MAX_ARGUMENT_BYTES = 200;

    auto cut = [](std::string& s, size_t limit) {
        if (s.size() <= limit) return;
        size_t n = limit;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
        s.resize(n);
        s += "...";
    };

    std::string arguments;
    if (tc.arguments.is_object())
    {
        for (auto it = tc.arguments.begin(); it != tc.arguments.end(); ++it)
        {
            std::string value = it.value().is_string()
                ? it.value().get<std::string>()
                : it.value().dump(-1, ' ', false, json::error_handler_t::replace);
            for (char& c : value)
                if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            cut(value, MAX_VALUE_BYTES);

            if (!arguments.empty()) arguments += ", ";
            arguments += it.key() + "=" + value;
        }
    }
    cut(arguments, MAX_ARGUMENT_BYTES);

    return "[Tool] " + tc.name + (arguments.empty() ? "" : " (" + arguments + ")") + "\n";
}

// Shared by both call sources handle_instance_tools() drains - see its own
// comment in ai_root.h. Applies the tool_calls_this_turn cap (see ai_root.h),
// then routes to whichever tool's check() claims tc.name (see the
// TOOL_BASE comment in tools.h) - an unrecognized name gets an error
// result back instead of ever reaching a tool.
void ai_root::dispatch_tool_call(IO_WORKER_CLASS& io_worker, const ToolCall& tc, CLASS_SYSTEM* system, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms)
{
    // Guard against a runaway chain - see tool_calls_this_turn's comment in
    // ai_root.h. Deliberately calls send_tool_result() only, not
    // integrate_tool_result() - the latter is what would start another
    // DIRECTOR_NOTE round-trip and keep a chain going. This just logs the
    // refusal and stops dead; the model gets a real chance to reply in
    // text on its next natural turn instead.
    if (tool_calls_this_turn >= PROPS.max_tool_calls_per_turn) {
        log("[System] Tool call capped this turn: " + tc.name + "\n");
        send_tool_result(tc.id, "Error: Too many tool calls this turn - stopping here to avoid a loop.");
        return;
    }
    ++tool_calls_this_turn;

    // Tell the user in the system box that a tool is being run - every tool,
    // built-in or remote, passes through here. (The chat.log() "Tool call
    // received" lines in each tool's check() go nowhere - log() is stubbed.)
    comms.INPUT_FROM_SYSTEM.add_to(tool_call_box_line(tc));

    // Built-ins first, same check()-loop as always - each tool decides for
    // itself whether tc.name is its own. Only if nothing in tools_list
    // claims it does this fall through to tool_worker: queued via
    // put_pending_call(), with a real answer (or a timeout error,
    // tool_worker.h's own CALL_TIMEOUT_SECONDS) arriving later via
    // get_pending_result(), drained in process()'s own PART 5 (ai_root.cpp) -
    // not synchronously here, unlike the check()-based path built-ins use.
    bool handled = false;
    for (auto& tool : tools_list) {
        if (tool->check(io_worker, *this, system, tools_list, tool_worker, comms, tc)) { handled = true; break; }
    }

    if (!handled && tool_worker) {
        outstanding_tool_call_ids.push_back(tc.id);
        owned_tool_call_ids.push_back(tc.id);
        tool_worker->put_pending_call(tc);
        handled = true;
    }

    if (!handled) {
        log("[System] Tool error call received: " + tc.name + "\n");
        send_tool_result(tc.id, "Error: Tool '" + tc.name + "' is not recognized by the system.");
    }
}

void ai_root::handle_instance_tools(IO_WORKER_CLASS& io_worker, CLASS_SYSTEM* system, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms)
{
    // System-injected calls (e.g. a timer's on_expire action - see
    // TOOL_REMOTE::monitor_tool()) - drained independently of the model's
    // own last_received.tool_calls below, see pending_tool_calls' comment
    // in ai_root.h for why. Held back while a response is actively streaming,
    // same as the model-issued path below, so it never interleaves with
    // in-flight generation.
    if (!is_processing) {
        while (!pending_tool_calls.empty()) {
            ToolCall tc = pending_tool_calls.front();
            pending_tool_calls.pop();
            dispatch_tool_call(io_worker, tc, system, tools_list, tool_worker, comms);
        }
    }

    bool is_ready_for_tools = !is_processing &&
                              last_received.complete &&
                              !last_received.tool_calls.empty();

    if (is_ready_for_tools) {
        // Take ownership of the calls and clear the queue
        auto pending_calls = last_received.tool_calls;
        last_received.tool_calls.clear();

        for (auto& tc : pending_calls) {
            dispatch_tool_call(io_worker, tc, system, tools_list, tool_worker, comms);
        }
    }
}

#endif
