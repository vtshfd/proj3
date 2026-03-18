#ifndef SHARED_H
#define SHARED_H

#include <sys/types.h>

#define TABLE_SIZE 20
#define BILLION 1000000000

struct SharedClock {
    unsigned int sec;
    unsigned int nano;
};

struct MsgBox {
    long mtype;
    int stillRunning;   /* 1 = keep going  0 = worker is done */
    pid_t pid;
};

struct PCB {
    int occupied;
    pid_t pid;
    int startSeconds;
    int startNano;
    int endingTimeSeconds;
    int endingTimeNano;
    int messagesSent;
};

#endif
