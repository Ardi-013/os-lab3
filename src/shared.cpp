#include "shared.h"

#include <cstdio>
#include <cstring>
#include <string>

static constexpr uint32_t SHARED_MAGIC = 0x4C414233u;
static SharedData *g_data = nullptr;

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static HANDLE g_mutex = NULL;
static HANDLE g_mapping = NULL;

bool shared_open(const char *name) {
    std::string mutex_name = std::string("Local\\") + name + "_mutex";
    std::string shm_name = std::string("Local\\") + name + "_shm";

    g_mutex = CreateMutexA(NULL, FALSE, mutex_name.c_str());
    if (!g_mutex) return false;

    DWORD w = WaitForSingleObject(g_mutex, INFINITE);
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    g_mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                   0, sizeof(SharedData), shm_name.c_str());
    if (!g_mapping) {
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    g_data = static_cast<SharedData *>(
        MapViewOfFile(g_mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedData)));
    if (!g_data) {
        CloseHandle(g_mapping);
        g_mapping = NULL;
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    if (g_data->magic != SHARED_MAGIC) {
        std::memset(g_data, 0, sizeof(*g_data));
        g_data->magic = SHARED_MAGIC;
    }
    g_data->attached++;
    ReleaseMutex(g_mutex);
    return true;
}

void shared_lock() {
    if (g_mutex) WaitForSingleObject(g_mutex, INFINITE);
}

void shared_unlock() {
    if (g_mutex) ReleaseMutex(g_mutex);
}

void shared_close() {
    if (g_data && g_mutex) {
        shared_lock();
        if (g_data->attached > 0) g_data->attached--;
        shared_unlock();
    }
    if (g_data) {
        UnmapViewOfFile(g_data);
        g_data = nullptr;
    }
    if (g_mapping) {
        CloseHandle(g_mapping);
        g_mapping = NULL;
    }
    if (g_mutex) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
    }
}

#else
#include <cerrno>
#include <fcntl.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static sem_t *g_sem = SEM_FAILED;
static std::string g_shm_name;

bool shared_open(const char *name) {
    std::string sem_name = std::string("/") + name + "_sem";
    g_shm_name = std::string("/") + name + "_shm";

    g_sem = sem_open(sem_name.c_str(), O_CREAT, 0600, 1);
    if (g_sem == SEM_FAILED) return false;

    while (sem_wait(g_sem) == -1 && errno == EINTR) {}

    int fd = shm_open(g_shm_name.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd < 0) {
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    if (ftruncate(fd, sizeof(SharedData)) != 0) {
        close(fd);
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    void *ptr = mmap(NULL, sizeof(SharedData), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (ptr == MAP_FAILED) {
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    g_data = static_cast<SharedData *>(ptr);
    if (g_data->magic != SHARED_MAGIC) {
        std::memset(g_data, 0, sizeof(*g_data));
        g_data->magic = SHARED_MAGIC;
    }
    g_data->attached++;
    sem_post(g_sem);
    return true;
}

void shared_lock() {
    if (g_sem != SEM_FAILED) {
        while (sem_wait(g_sem) == -1 && errno == EINTR) {}
    }
}

void shared_unlock() {
    if (g_sem != SEM_FAILED) {
        sem_post(g_sem);
    }
}

void shared_close() {
    bool unlink_shm = false;
    if (g_data && g_sem != SEM_FAILED) {
        shared_lock();
        if (g_data->attached > 0) g_data->attached--;
        if (g_data->attached == 0) unlink_shm = true;
        shared_unlock();
    }
    if (g_data) {
        munmap(g_data, sizeof(SharedData));
        g_data = nullptr;
    }
    if (unlink_shm && !g_shm_name.empty()) {
        shm_unlink(g_shm_name.c_str());
    }
    if (g_sem != SEM_FAILED) {
        sem_close(g_sem);
        g_sem = SEM_FAILED;
    }
}

#endif

SharedData *shared_data() {
    return g_data;
}
