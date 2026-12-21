#ifndef tools_task_runner_h
#define tools_task_runner_h

// TOOL_TASK_RUNNER - the "run_automation_task" tool. Moved out of tools.h/.cpp
// (2026-12-21) because it had grown large; nothing in it changed. Its script
// state machine (SCRIPT_STATE, command_*()) is in tools_task_script.h/.cpp.

#include "tools.h"

class TOOL_TASK_RUNNER : public TOOL_BASE
{
    private:
        TASK_SIMPLE_MANAGER task_manager;

        bool iequals(const std::string& a, const std::string& b);

        // Matches args["intent_phrase"] against task_manager's list, then spawns
        // a background ai_root (chat.spawn_background_task()) and drives
        // it through the matched task's whole command sequence synchronously -
        // not a single instruction handed back to the model.
        void handle_tool(IO_WORKER_CLASS& io_worker, ai_root& chat, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const std::string& name, const json& args, const std::string& tc_id);

        std::filesystem::path OLLI_DIRECTORY;

        // How many tasks are running inside one another right now, through
        // [RUN:name] (tools_task_script.h). Nested runs happen one inside the
        // other on the same thread, so a plain int is enough.
        int run_depth = 0;

    public:
        void configure(ai_root& chat) override;
        void register_tool(ai_root& chat, json& tools) override;
        bool check(IO_WORKER_CLASS& io_worker, ai_root& chat, CLASS_SYSTEM* system, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms, const ToolCall& tc) override;

        // No periodic work needed - no automation-loop equivalent of a
        // permission-gated background poll (e.g. TOOL_WEB_SEARCH, if it
        // ever grew one) exists here (yet). A no-op, but still called
        // every process() tick like every other tool's.
        void monitor_tool(ai_root& chat, CLASS_SYSTEM* system, std::vector<std::unique_ptr<TOOL_BASE>>& tools_list, TOOL_WORKER_CLASS* tool_worker, COMMS& comms) override;
};

#endif
