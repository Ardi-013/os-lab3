#include "platform.h"
#include "proclaunch.h"
#include "shared.h"

#include <atomic>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <csignal>
#include <pthread.h>
#endif

static const char *LOG_FILE = "lab3.log";
static std::atomic<bool> g_stop{false};
static std::atomic<bool> g_done{false};
static char g_self[1024] = {};

static pl_process g_child[2] = {};
static bool g_running[2] = {false, false};

/* Вызывается только под shared_lock() */
static void log_line(const char *fmt, ...) {
    FILE *f = std::fopen(LOG_FILE, "a");
    if (!f) return;

    char tbuf[64];
    format_time(tbuf, sizeof(tbuf));

    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    std::fprintf(f, "[%s] PID %" PRId64 ": %s\n", tbuf, my_pid(), msg);
    std::fflush(f);
    std::fclose(f);
}

static void poll_children() {
    for (int i = 0; i < 2; ++i) {
        if (g_running[i]) {
            int code = 0;
            if (pl_poll(&g_child[i], &code) != 0) {
                g_running[i] = false;
            }
        }
    }
}

static void spawn_copies() {
    for (int i = 0; i < 2; ++i) {
        if (g_running[i]) {
            int code = 0;
            if (pl_poll(&g_child[i], &code) == 0) {
                shared_lock();
                log_line("copy %d (pid %ld) is still running, not started",
                         i + 1, g_child[i].pid);
                shared_unlock();
                continue;
            }
            g_running[i] = false;
        }
        const char *args[] = { g_self, i == 0 ? "--copy1" : "--copy2", NULL };
        if (pl_start(args, &g_child[i]) == 0) {
            g_running[i] = true;
        } else {
            shared_lock();
            log_line("failed to start copy %d", i + 1);
            shared_unlock();
        }
    }
}

static void timer_thread() {
    int64_t start = mono_ms();
    int64_t next_300  = start + 300;
    int64_t next_1000 = start + 1000;
    int64_t next_3000 = start + 3000;
    bool is_leader = false;

    while (!g_stop.load()) {
        int64_t now = mono_ms();
        int64_t next_ev = next_300;
        if (next_1000 < next_ev) next_ev = next_1000;
        if (next_3000 < next_ev) next_ev = next_3000;

        if (now < next_ev) {
            int64_t wait_ms = next_ev - now;
            if (wait_ms > 50) wait_ms = 50;
            sleep_ms(wait_ms);
            continue;
        }

        if (now >= next_300) {
            next_300 += 300;
            shared_lock();
            SharedData *d = shared_data();
            d->counter += 1;
            int64_t cur = mono_ms();
            if (d->leader_pid == my_pid()) {
                d->leader_beat = cur;
            } else if (d->leader_pid == 0 || cur - d->leader_beat > 1000) {
                d->leader_pid = my_pid();
                d->leader_beat = cur;
                log_line("became the leader");
            }
            is_leader = (d->leader_pid == my_pid());
            shared_unlock();

            poll_children();
        }

        if (now >= next_1000) {
            next_1000 += 1000;
            if (is_leader) {
                shared_lock();
                log_line("counter = %" PRId64, shared_data()->counter);
                shared_unlock();
            }
        }

        if (now >= next_3000) {
            next_3000 += 3000;
            if (is_leader) {
                spawn_copies();
            }
        }
    }
}

#ifdef _WIN32
static BOOL WINAPI on_console_ctrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_stop = true;
        CloseHandle(GetStdHandle(STD_INPUT_HANDLE));
        for (int i = 0; i < 200 && !g_done.load(); ++i) {
            Sleep(20);
        }
        return TRUE;
    }
    return FALSE;
}
#else
static void on_sigint(int) {
    g_stop = true;
}
#endif

static int run_copy1() {
    if (!shared_open("lab3")) return 1;
    shared_lock();
    log_line("start (copy 1)");
    shared_data()->counter += 10;
    log_line("exit (copy 1)");
    shared_unlock();
    shared_close();
    return 0;
}

static int run_copy2() {
    if (!shared_open("lab3")) return 1;
    shared_lock();
    log_line("start (copy 2)");
    shared_data()->counter *= 2;
    shared_unlock();

    sleep_ms(2000);

    shared_lock();
    shared_data()->counter /= 2;
    log_line("exit (copy 2)");
    shared_unlock();
    shared_close();
    return 0;
}

int main(int argc, char *argv[]) {
    if (argc >= 2 && std::strcmp(argv[1], "--copy1") == 0) return run_copy1();
    if (argc >= 2 && std::strcmp(argv[1], "--copy2") == 0) return run_copy2();

#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif

    if (!self_path(g_self, sizeof(g_self))) {
        std::fprintf(stderr, "Failed to get executable path\n");
        return 1;
    }

    if (!shared_open("lab3")) {
        std::fprintf(stderr, "Failed to open shared memory\n");
        return 1;
    }

    shared_lock();
    log_line("start");
    shared_unlock();

    std::printf("Lab 3 started (PID %" PRId64 "). Enter a number to set counter, or 'q' to quit.\n",
                my_pid());
    std::fflush(stdout);

#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_ctrl, TRUE);
    std::thread timer(timer_thread);
#else
    sigset_t set, old;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    pthread_sigmask(SIG_BLOCK, &set, &old);
    std::thread timer(timer_thread);
    pthread_sigmask(SIG_SETMASK, &old, NULL);

    struct sigaction sa = {};
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
#endif

    char line[128];
    while (!g_stop.load()) {
        if (!std::fgets(line, sizeof(line), stdin)) {
            break;
        }
        size_t len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;
        if (std::strcmp(line, "q") == 0 || std::strcmp(line, "Q") == 0) {
            break;
        }
        char *end = nullptr;
        long long val = std::strtoll(line, &end, 10);
        if (end != line && *end == '\0') {
            shared_lock();
            shared_data()->counter = static_cast<int64_t>(val);
            shared_unlock();
            std::printf("Counter set to %lld\n", val);
            std::fflush(stdout);
        } else {
            std::printf("Enter an integer or 'q' to quit.\n");
            std::fflush(stdout);
        }
    }

    g_stop = true;
    timer.join();

    shared_lock();
    if (shared_data()->leader_pid == my_pid()) {
        shared_data()->leader_pid = 0;
    }
    shared_unlock();

    for (int i = 0; i < 2; ++i) {
        if (g_running[i]) {
            int code = 0;
            pl_wait(&g_child[i], &code);
            g_running[i] = false;
        }
    }

    shared_lock();
    log_line("exit");
    shared_unlock();
    shared_close();

    g_done = true;
    return 0;
}
