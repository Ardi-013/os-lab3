#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "proclaunch.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static int needs_quoting(const char *arg) {
    if (arg[0] == '\0') return 1;
    for (const char *p = arg; *p != '\0'; ++p) {
        if (*p == ' ' || *p == '\t' || *p == '"') return 1;
    }
    return 0;
}

static size_t format_arg(const char *arg, char *out) {
    size_t len = 0;
    if (!needs_quoting(arg)) {
        size_t n = strlen(arg);
        if (out) memcpy(out, arg, n);
        return n;
    }

    if (out) out[len] = '"';
    len++;

    const char *p = arg;
    while (*p != '\0') {
        size_t bs = 0;
        while (*p == '\\') {
            bs++;
            p++;
        }
        if (*p == '\0') {
            for (size_t i = 0; i < bs * 2; ++i) {
                if (out) out[len] = '\\';
                len++;
            }
            break;
        } else if (*p == '"') {
            for (size_t i = 0; i < bs * 2 + 1; ++i) {
                if (out) out[len] = '\\';
                len++;
            }
            if (out) out[len] = '"';
            len++;
            p++;
        } else {
            for (size_t i = 0; i < bs; ++i) {
                if (out) out[len] = '\\';
                len++;
            }
            if (out) out[len] = *p;
            len++;
            p++;
        }
    }

    if (out) out[len] = '"';
    len++;
    return len;
}

static char *build_cmdline(const char *const argv[]) {
    size_t total = 0;
    for (size_t i = 0; argv[i] != NULL; ++i) {
        if (i > 0) total++;
        total += format_arg(argv[i], NULL);
    }

    char *cmd = (char *)malloc(total + 1);
    if (!cmd) return NULL;

    size_t pos = 0;
    for (size_t i = 0; argv[i] != NULL; ++i) {
        if (i > 0) cmd[pos++] = ' ';
        pos += format_arg(argv[i], cmd + pos);
    }
    cmd[pos] = '\0';
    return cmd;
}

int pl_start(const char *const argv[], pl_process *proc) {
    if (!argv || !argv[0] || !proc) return -1;
    proc->handle = 0;
    proc->pid = -1;

    char *cmd = build_cmdline(argv);
    if (!cmd) return -1;

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    free(cmd);
    if (!ok) return -1;

    CloseHandle(pi.hThread);
    proc->handle = (intptr_t)pi.hProcess;
    proc->pid = (long)pi.dwProcessId;
    return 0;
}

int pl_wait(pl_process *proc, int *exit_code) {
    if (!proc || proc->handle == 0) return -1;
    HANDLE h = (HANDLE)proc->handle;

    if (WaitForSingleObject(h, INFINITE) != WAIT_OBJECT_0) {
        return -1;
    }

    DWORD code = 0;
    BOOL ok = GetExitCodeProcess(h, &code);
    CloseHandle(h);
    proc->handle = 0;

    if (!ok) return -1;
    if (exit_code) *exit_code = (int)code;
    return 0;
}

int pl_poll(pl_process *proc, int *exit_code) {
    if (!proc || proc->handle == 0) return -1;
    HANDLE h = (HANDLE)proc->handle;

    DWORD res = WaitForSingleObject(h, 0);
    if (res == WAIT_TIMEOUT) return 0;
    if (res != WAIT_OBJECT_0) return -1;

    DWORD code = 0;
    BOOL ok = GetExitCodeProcess(h, &code);
    CloseHandle(h);
    proc->handle = 0;

    if (!ok) return -1;
    if (exit_code) *exit_code = (int)code;
    return 1;
}

#else

#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

static int decode_status(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

int pl_start(const char *const argv[], pl_process *proc) {
    if (!argv || !argv[0] || !proc) return -1;
    proc->handle = 0;
    proc->pid = -1;

    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;
    if (fcntl(pipefd[1], F_SETFD, FD_CLOEXEC) != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    if (pid == 0) {
        close(pipefd[0]);
        execvp(argv[0], (char *const *)argv);
        int err = errno;
        ssize_t ignored = write(pipefd[1], &err, sizeof(err));
        (void)ignored;
        close(pipefd[1]);
        _exit(127);
    }

    close(pipefd[1]);
    int child_err = 0;
    ssize_t n;
    do {
        n = read(pipefd[0], &child_err, sizeof(child_err));
    } while (n < 0 && errno == EINTR);
    close(pipefd[0]);

    if (n > 0) {
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        return -1;
    }

    proc->pid = (long)pid;
    return 0;
}

int pl_wait(pl_process *proc, int *exit_code) {
    if (!proc || proc->pid <= 0) return -1;

    int status = 0;
    pid_t r;
    do {
        r = waitpid((pid_t)proc->pid, &status, 0);
    } while (r < 0 && errno == EINTR);

    if (r < 0) return -1;
    proc->pid = -1;
    if (exit_code) *exit_code = decode_status(status);
    return 0;
}

int pl_poll(pl_process *proc, int *exit_code) {
    if (!proc || proc->pid <= 0) return -1;

    int status = 0;
    pid_t r;
    do {
        r = waitpid((pid_t)proc->pid, &status, WNOHANG);
    } while (r < 0 && errno == EINTR);

    if (r == 0) return 0;
    if (r < 0) return -1;

    proc->pid = -1;
    if (exit_code) *exit_code = decode_status(status);
    return 1;
}

#endif
