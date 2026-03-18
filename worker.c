#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/shm.h>
#include <sys/types.h>
#include <unistd.h>
#include "shared.h"

//checks if current simulated time has reached/passed target stopN time
static int time_is_up(unsigned int nowS, unsigned int nowN, unsigned int stopS, unsigned int stopN) {
    if (nowS > stopS) {
        return 1;
    }
    if (nowS == stopS && nowN >= stopN) {
        return 1;
    }
    return 0;
}

//adds times stores in *outS AND *outN
static void add_time(unsigned int baseS, unsigned int baseN,
                     unsigned int plusS, unsigned int plusN,
                     unsigned int *outS, unsigned int *outN) {
    unsigned long long totalN = (unsigned long long)baseN + plusN;
    unsigned int carry = (unsigned int)(totalN / BILLION);
    *outN = (unsigned int)(totalN % BILLION);
    *outS = baseS + plusS + carry;
}

//Sets worker up uses Shared clock and message queue
//Computes when it should quit with quitSec
int main(int argc, char *argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Worker.c : need seconds and nanoseconds\n");
        return 1;
    }

    char *shmTxt = getenv("OSS_SHM_ID");
    char *msgTxt = getenv("OSS_MSG_ID");
    if (shmTxt == NULL || msgTxt == NULL) {
        fprintf(stderr, "Worker.c : missing shared memory/message queue ids\n");
        return 1;
    }

    int staySec = atoi(argv[1]);
    int stayNano = atoi(argv[2]);
    int shmId = atoi(shmTxt);
    int msgId = atoi(msgTxt);

    struct SharedClock *fakeClock = (struct SharedClock *)shmat(shmId, NULL, 0);
    if (fakeClock == (void *)-1) {
        perror("worker shmat");
        return 1;
    }

    unsigned int quitSec = 0;
    unsigned int quitNano = 0;
    add_time(fakeClock->sec, fakeClock->nano,
             (unsigned int)staySec, (unsigned int)stayNano,
             &quitSec, &quitNano);
//ai helped with formating this section
    printf("WORKER PID:%d PPID:%d SysClockS:%u SysclockNano:%u\n",
           getpid(), getppid(), fakeClock->sec, fakeClock->nano);
    printf("TermTimeS:%u TermTimeNano:%u\n", quitSec, quitNano);
    printf("--Just Starting\n");
    fflush(stdout);

    int msgsGot = 0;
    struct MsgBox note;

//Worker waits until simulated time is up quitSec
    while (1) {
        if (msgrcv(msgId, &note, sizeof(struct MsgBox) - sizeof(long), (long)getpid(), 0) == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("worker msgrcv");
            shmdt(fakeClock);
            return 1;
        }

        msgsGot++;

        if (time_is_up(fakeClock->sec, fakeClock->nano, quitSec, quitNano)) {
            printf("WORKER PID:%d PPID:%d SysClockS:%u SysclockNano:%u\n",
                   getpid(), getppid(), fakeClock->sec, fakeClock->nano);
            printf("TermTimeS:%u TermTimeNano:%u\n", quitSec, quitNano);
            printf("Terminating after sending message back to oss after %d received messages.\n", msgsGot);
            fflush(stdout);
			
			//tells oss the worker is still running
            note.mtype = 1;
            note.stillRunning = 0;
            note.pid = getpid();
            if (msgsnd(msgId, &note, sizeof(struct MsgBox) - sizeof(long), 0) == -1) {
                perror("worker msgsnd");
            }
            break;
        }

        printf("WORKER PID:%d PPID:%d SysClockS:%u SysclockNano:%u\n",
               getpid(), getppid(), fakeClock->sec, fakeClock->nano);
        printf("TermTimeS:%u TermTimeNano:%u\n", quitSec, quitNano);
        printf("--%d message received from oss\n", msgsGot);
        fflush(stdout);

        note.mtype = 1;
        note.stillRunning = 1;
        note.pid = getpid();
        if (msgsnd(msgId, &note, sizeof(struct MsgBox) - sizeof(long), 0) == -1) {
            perror("worker msgsnd");
            break;
        }
    }

    shmdt(fakeClock);
    return 0;
}
