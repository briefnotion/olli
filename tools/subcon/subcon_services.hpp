// Services any remote tool can ask subcon for - see ../SERVICES.md. Nothing
// here knows what a particular tool is about.
//
// Judge (built): a tool sends an event on its subcon link,
//   var: {"name": "ai.judge", "value": "<JSON text>"}
//   value: {"id", "question", "text", "answers": [..], "reply_tool"}
// and subcon later calls reply_tool with {"id", "answer"}. The answer is
// always one of "answers". No answer means "ask again later".
//
// The text is written by strangers, so the model gets no tools and its reply
// is held to the allowed answers. reply_tool must start with "subcon_reply_":
// a request can never make subcon call anything else.
//
// Runs on the main loop's thread and never waits: the model call goes through
// the shared JOB_WORKER, and only while the think cycle is idle.

#pragma once

#include "job_worker.hpp"
#include "tool_server.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

class SUBCON_SERVICES {
    public:
        using LOG_FN = std::function<void(const std::string&, bool)>;

        SUBCON_SERVICES(SUBCON_TOOL_SERVER& server_, JOB_WORKER& worker_, LOG_FN log_)
            : server(server_), worker(worker_), log(std::move(log_)) {}

        void set_model(const OLLAMA_SETTINGS& s) { settings = s; ready = true; }

        static bool is_request(const SERVER_NOTICE& notice)
        {
            return notice.kind == SERVER_NOTICE::EVENT && notice.var_name == "ai.judge";
        }

        // Checks a request and queues it. Returns at once.
        void handle(const SERVER_NOTICE& notice);

        // Starts the next question when the model is free.
        void tick(bool reasoner_idle);

        // True if the result was one of ours.
        bool on_job_result(const JOB_RESULT& result);

    private:
        struct REQUEST {
            std::string id;
            std::string question;
            std::string text;
            std::vector<std::string> answers;
            std::string reply_tool;
        };

        // Far above the reasoner's and the remember list's job numbers.
        static constexpr uint64_t OUR_JOB_IDS = 1ULL << 62;
        static constexpr size_t MAX_WAITING = 20;

        SUBCON_TOOL_SERVER& server;
        JOB_WORKER& worker;
        LOG_FN log;
        OLLAMA_SETTINGS settings;
        bool ready = false;

        std::deque<REQUEST> waiting;
        REQUEST current;
        uint64_t job_id = 0; // 0: nothing outstanding
        uint64_t next_job = OUR_JOB_IDS;
};
