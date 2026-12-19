#include "platform.h"

#include <cstdio>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void format_time(char *buf, size_t size) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::snprintf(buf, size, "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  t.wYear, t.wMonth, t.wDay,
                  t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
}

int64_t mono_ms() {
    return static_cast<int64_t>(GetTickCount64());
}

void sleep_ms(int64_t ms) {
    if (ms > 0) Sleep(static_cast<DWORD>(ms));
}

int64_t my_pid() {
    return static_cast<int64_t>(GetCurrentProcessId());
}

bool self_path(char *buf, size_t size) {
    DWORD n = GetModuleFileNameA(NULL, buf, static_cast<DWORD>(size));
    return n > 0 && n < size;
}

#else
#include <ctime>
#include <unistd.h>

void format_time(char *buf, size_t size) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm_val;
    localtime_r(&ts.tv_sec, &tm_val);
    char date[32];
    std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &tm_val);
    std::snprintf(buf, size, "%s.%03ld", date, ts.tv_nsec / 1000000L);
}

int64_t mono_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000L;
}

void sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = static_cast<time_t>(ms / 1000);
    ts.tv_nsec = static_cast<long>((ms % 1000) * 1000000L);
    nanosleep(&ts, NULL);
}

int64_t my_pid() {
    return static_cast<int64_t>(getpid());
}

bool self_path(char *buf, size_t size) {
    if (size == 0) return false;
    ssize_t n = readlink("/proc/self/exe", buf, size - 1);
    if (n <= 0 || static_cast<size_t>(n) >= size) return false;
    buf[n] = '\0';
    return true;
}

#endif
