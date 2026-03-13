#ifndef COMMON_H
#define COMMON_H

#include <sys/types.h>

#define PCB_TABLE_SIZE 20

typedef struct {
    unsigned int sec;
    unsigned int nano;
} shmclock_t;

typedef struct {
    int occupied;
    pid_t pid;
    unsigned int startSeconds;
    unsigned int startNano;
    unsigned int endingTimeSeconds;
    unsigned int endingTimeNano;
    unsigned int messagesSent;
} PCB;

typedef struct {
    long mtype;
    int data;   // 1 = still running, 0 = terminating
    pid_t pid;
} message_t;

static inline void normalize_time(unsigned int *s, unsigned int *n) {
    if (*n >= 1000000000U) {
        *s += *n / 1000000000U;
        *n %= 1000000000U;
    }
}

static inline void add_time(unsigned int s1, unsigned int n1,
                            unsigned int s2, unsigned int n2,
                            unsigned int *outS, unsigned int *outN) {
    *outS = s1 + s2;
    *outN = n1 + n2;
    normalize_time(outS, outN);
}

static inline int time_ge(unsigned int s1, unsigned int n1,
                          unsigned int s2, unsigned int n2) {
    return (s1 > s2) || (s1 == s2 && n1 >= n2);
}

#endif
