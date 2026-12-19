#ifndef SHARED_H
#define SHARED_H

#include <cstdint>

struct SharedData {
    uint32_t magic;
    int32_t  attached;
    int64_t  counter;
    int64_t  leader_pid;
    int64_t  leader_beat;
};

bool        shared_open(const char *name);
void        shared_close();
void        shared_lock();
void        shared_unlock();
SharedData *shared_data();

#endif
