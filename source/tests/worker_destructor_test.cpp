// Shows the 2026-12-01 hang pattern and its fix with the real THREADING_INFO (not part of the olli build). From source/:
//   g++ -std=c++17 -Wall -Wextra -pthread -I../../json/include -o tests/worker_destructor_test tests/worker_destructor_test.cpp threading.cpp fled_time.cpp && ./tests/worker_destructor_test
// A worker whose thread uses a member that is destroyed BEFORE the THREADING_INFO (declared after it, like key_input in
// IO_WORKER_CLASS). "Old": nothing stops the thread in the destructor body -> the member's destructor makes the thread
// block (like key_input's destructor putting the tty back in blocking mode) and the future's join waits forever.
// "Fixed": the destructor body stops and joins first (what ~IO_WORKER_CLASS / ~TOOL_WORKER_CLASS do now).
#include "../threading.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <unistd.h>
#include <sys/wait.h>

struct Terminal   // stands in for KEYBOARD_INPUT
{
    std::atomic<bool> blocking{false};
    ~Terminal() { blocking = true; }   // like tcsetattr(oldt): afterwards read() would block until a key is pressed
};

struct Worker
{
    THREADING_INFO THREAD_CONTROL;      // declared first -> destroyed last
    std::atomic<bool> RUN{false};
    Terminal terminal;                  // declared after -> destroyed before THREAD_CONTROL
    bool fixed;

    explicit Worker(bool fixed_) : fixed(fixed_) {}
    void start()
    {
        THREAD_CONTROL.create(1000);
        THREAD_CONTROL.start_render_thread([this]() {
            RUN = true;
            while (RUN) {
                if (terminal.blocking) { for (;;) pause(); }   // "read(0) with nothing typed"
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
        while (!RUN) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void thread_stop() { RUN = false; THREAD_CONTROL.wait_for_thread_to_finish(); }
    ~Worker() { if (fixed && THREAD_CONTROL.is_running()) thread_stop(); }
};

static int run_case(bool fixed)
{
    pid_t pid = fork();
    if (pid == 0) {
        alarm(4);                       // the hang is killed by SIGALRM after 4 s
        { Worker w(fixed); w.start(); }  // leave the scope WITHOUT calling thread_stop(): the exception-unwinding case
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;   // 0 = finished, 1 = hung/killed
}

int main()
{
    const int old_hung = run_case(false);
    const int fixed_hung = run_case(true);
    std::printf("  %s old pattern hangs (as it did live): %s\n", old_hung ? "ok  " : "FAIL", old_hung ? "killed after 4 s" : "finished");
    std::printf("  %s fixed pattern finishes: %s\n", !fixed_hung ? "ok  " : "FAIL", !fixed_hung ? "yes" : "HUNG");
    std::printf("\n%s\n", (old_hung && !fixed_hung) ? "ALL OK" : "SOME FAILED");
    return (old_hung && !fixed_hung) ? 0 : 1;
}
