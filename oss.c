#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/shm.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "shared.h"

static struct PCB kidTable[TABLE_SIZE];
static struct SharedClock *fakeClock = NULL;
static int shmId = -1;
static int msgId = -1;
static FILE *logThing = NULL;
static volatile sig_atomic_t stopNow = 0; //flag used for signals.

static int totalLaunched = 0;
static int totalMessagesFromOss = 0;

static void catch_signal(int sig) {
    (void)sig;
    stopNow = 1;
}
//AI assisted block
//Tells the output to go to the screen and log
static void say_both(const char *fmt, ...) {
    va_list a1;
    va_list a2;
    va_start(a1, fmt);
    va_copy(a2, a1);
    vprintf(fmt, a1);
    fflush(stdout);
    if (logThing != NULL) {
        vfprintf(logThing, fmt, a2);
        fflush(logThing);
    }
    va_end(a2);
    va_end(a1);
}
//overflows nanoseconds to seconds
static void add_to_clock(unsigned int plusNano) {
    if (fakeClock == NULL) {
        return;
    }
    unsigned long long whole = (unsigned long long)fakeClock->nano + plusNano;
    fakeClock->sec += (unsigned int)(whole / BILLION);
    fakeClock->nano = (unsigned int)(whole % BILLION);
}

static void add_big_time(unsigned int baseS, unsigned int baseN,
                         unsigned long long extraNano,
                         int *outS, int *outN) {
    unsigned long long full = (unsigned long long)baseN + extraNano;
    *outS = (int)(baseS + (full / BILLION));
    *outN = (int)(full % BILLION);
}

//checks if current time has passed target time
static int time_reached(unsigned int nowS, unsigned int nowN,
                        unsigned int wantS, unsigned int wantN) {
    if (nowS > wantS) {
        return 1;
    }
    if (nowS == wantS && nowN >= wantN) {
        return 1;
    }
    return 0;
}
//Clears ONE PCB entry so the slot can be used
static void zero_one_spot(int spot) {
    kidTable[spot].occupied = 0;
    kidTable[spot].pid = 0;
    kidTable[spot].startSeconds = 0;
    kidTable[spot].startNano = 0;
    kidTable[spot].endingTimeSeconds = 0;
    kidTable[spot].endingTimeNano = 0;
    kidTable[spot].messagesSent = 0;
}

static void setup_table(void) {
    int i;
    for (i = 0; i < TABLE_SIZE; i++) {
        zero_one_spot(i);
    }
}

static int count_alive_kids(void) {
    int i;
    int count = 0;
    for (i = 0; i < TABLE_SIZE; i++) {
        if (kidTable[i].occupied) {
            count++;
        }
    }
    return count;
}

static int first_open_spot(void) {
    int i;
    for (i = 0; i < TABLE_SIZE; i++) {
        if (!kidTable[i].occupied) {
            return i;
        }
    }
    return -1;
}

static int find_spot_by_pid(pid_t pid) {
    int i;
    for (i = 0; i < TABLE_SIZE; i++) {
        if (kidTable[i].occupied && kidTable[i].pid == pid) {
            return i;
        }
    }
    return -1;
}
//Choses the next worker in round-robin order
//if lastspot was the last table entry used then it looks at next entry
static int next_round_robin_spot(int lastSpot) {
    int i;
    for (i = 1; i <= TABLE_SIZE; i++) {
        int check = (lastSpot + i) % TABLE_SIZE;
        if (kidTable[check].occupied) {
            return check;
        }
    }
    return -1;
}

//prints process table and CURRENT simulated clock
static void show_table(void) {
    int i;
    say_both("OSS PID:%d SysClockS:%u SysclockNano:%u\n",
             getpid(), fakeClock->sec, fakeClock->nano);
    say_both("Process Table:\n");
    say_both("Entry Occupied PID StartS StartN EndingTS EndingTN MessagesSent\n");
    for (i = 0; i < TABLE_SIZE; i++) {
        say_both("%d %d %d %d %d %d %d %d\n",
                 i,
                 kidTable[i].occupied,
                 (int)kidTable[i].pid,
                 kidTable[i].startSeconds,
                 kidTable[i].startNano,
                 kidTable[i].endingTimeSeconds,
                 kidTable[i].endingTimeNano,
                 kidTable[i].messagesSent);
    }
}
//AI
//made sure I did not miss anything that has to be cleaned up
static void cleanup_everything(void) {
    int i;
    for (i = 0; i < TABLE_SIZE; i++) {
        if (kidTable[i].occupied && kidTable[i].pid > 0) {
            kill(kidTable[i].pid, SIGTERM);
        }
    }

    while (waitpid(-1, NULL, WNOHANG) > 0) {
        /* clean zombies if any */
    }

    if (fakeClock != NULL && fakeClock != (void *)-1) {
        shmdt(fakeClock);
        fakeClock = NULL;
    }
    if (shmId != -1) {
        shmctl(shmId, IPC_RMID, NULL);
        shmId = -1;
    }
    if (msgId != -1) {
        msgctl(msgId, IPC_RMID, NULL);
        msgId = -1;
    }
    if (logThing != NULL) {
        fclose(logThing);
        logThing = NULL;
    }
}

static void print_help(char *prog) {
    printf("Usage : %s [-h] [-n proc] [-s simul] [-t timelimit] [-i launchGap] [-f logfile]\n", prog);
    printf("Example: ./oss -n 3 -s 2 -t 4 -i 0.6 -f log.txt\n");
}


//generates random runtime in nanosecodns
static unsigned long long random_duration_ns(double maxLimit) {
    double low = 1.0;
    double high = maxLimit;
    if (high < low) {
        high = low;
    }
    double pick = low + (((double)rand() / (double)RAND_MAX) * (high - low));
    if (pick < 0.0) {
        pick = 0.0;
    }
    return (unsigned long long)(pick * 1000000000.0);
}
 
//picks a random delay for next child to be launcehd
static unsigned long long random_launch_gap_ns(double gapLimit) {
    if (gapLimit <= 0.0) {
        return 0;
    }
    double pick = ((double)rand() / (double)RAND_MAX) * gapLimit;
    if (pick < 0.0) {
        pick = 0.0;
    }
    return (unsigned long long)(pick * 1000000000.0);
}

static void put_next_launch_time(unsigned int *nextS, unsigned int *nextN, double launchGapLimit) {
    unsigned long long extra = random_launch_gap_ns(launchGapLimit);
    unsigned long long whole = (unsigned long long)fakeClock->nano + extra;
    *nextS = fakeClock->sec + (unsigned int)(whole / BILLION);
    *nextN = (unsigned int)(whole % BILLION);
}


//AI help with formatting and generating idea
//Finds na empty PCB chooses random runtime for child, fork() then sets things in child and exec() worker

static int launch_one_kid(double childTimeLimit, unsigned int *nextLaunchS, unsigned int *nextLaunchN) {
    int spot = first_open_spot();
    if (spot < 0) {
        return 0;
    }

    unsigned long long kidRunNs = random_duration_ns(childTimeLimit);
    int kidSecs = (int)(kidRunNs / BILLION);
    int kidNanos = (int)(kidRunNs % BILLION);

    pid_t babyPid = fork();
    if (babyPid < 0) {
        perror("fork");
        return 0;
    }

    if (babyPid == 0) {
        char secTxt[32];
        char nanoTxt[32];
        char shmTxt[32];
        char msgTxt[32];

        snprintf(secTxt, sizeof(secTxt), "%d", kidSecs);
        snprintf(nanoTxt, sizeof(nanoTxt), "%d", kidNanos);
        snprintf(shmTxt, sizeof(shmTxt), "%d", shmId);
        snprintf(msgTxt, sizeof(msgTxt), "%d", msgId);

        setenv("OSS_SHM_ID", shmTxt, 1);
        setenv("OSS_MSG_ID", msgTxt, 1);
        execl("./worker", "worker", secTxt, nanoTxt, (char *)NULL);
        perror("execl worker");
        _exit(1);
    }

    kidTable[spot].occupied = 1;
    kidTable[spot].pid = babyPid;
    kidTable[spot].startSeconds = (int)fakeClock->sec;
    kidTable[spot].startNano = (int)fakeClock->nano;
    kidTable[spot].messagesSent = 0;

    {
        int aliveAfterLaunch = count_alive_kids();
        unsigned long long estimateNs = kidRunNs * (unsigned long long)(aliveAfterLaunch > 0 ? aliveAfterLaunch : 1);
        add_big_time(fakeClock->sec, fakeClock->nano, estimateNs,
                     &kidTable[spot].endingTimeSeconds,
                     &kidTable[spot].endingTimeNano);
    }

    totalLaunched++;

    say_both("OSS : launched worker in table spot %d with PID %d at time %u:%u\n",
             spot, (int)babyPid, fakeClock->sec, fakeClock->nano);
    show_table();

    (void)nextLaunchS;
    (void)nextLaunchN;
    return 1;
}

static void reap_any_strays(void) {
    int status;
    pid_t deadKid;
    while ((deadKid = waitpid(-1, &status, WNOHANG)) > 0) {
        int spot = find_spot_by_pid(deadKid);
        if (spot >= 0) {
            say_both("OSS : worker in table spot %d with PID %d already left the system\n",
                     spot, (int)deadKid);
            zero_one_spot(spot);
        }
    }
}
//DEFAULT VALUES before uses passes options if user gives no values
int main(int argc, char *argv[]) {
    int opt;
    int totalWanted = 5;
    int maxAtOnce = 2;
    double childTimeLimit = 2.0;
    double launchGapLimit = 0.5;
    char logName[256] = "log.txt";

    unsigned int nextLaunchS = 0;
    unsigned int nextLaunchN = 0;
    unsigned int nextTableS = 0;
    unsigned int nextTableN = 500000000;
    int lastSpotUsed = -1;

    srand((unsigned int)(time(NULL) ^ getpid()));

    while ((opt = getopt(argc, argv, "hn:s:t:i:f:")) != -1) {
        switch (opt) {
            case 'h':
                print_help(argv[0]);
                return 0;
            case 'n':
                totalWanted = atoi(optarg);
                break;
            case 's':
                maxAtOnce = atoi(optarg);
                break;
            case 't':
                childTimeLimit = atof(optarg);
                break;
            case 'i':
                launchGapLimit = atof(optarg);
                break;
            case 'f':
                strncpy(logName, optarg, sizeof(logName) - 1);
                logName[sizeof(logName) - 1] = '\0';
                break;
            default:
                print_help(argv[0]);
                return 1;
        }
    }

    if (totalWanted < 1) {
        totalWanted = 1;
    }
    if (maxAtOnce < 1) {
        maxAtOnce = 1;
    }
    if (maxAtOnce > TABLE_SIZE) {
        maxAtOnce = TABLE_SIZE;
    }
    if (childTimeLimit < 1.0) {
        childTimeLimit = 1.0;
    }
    if (launchGapLimit < 0.0) {
        launchGapLimit = 0.0;
    }

    logThing = fopen(logName, "w");
    if (logThing == NULL) {
        perror("fopen log file");
        return 1;
    }
//create shared memory for simulated clock
    shmId = shmget(IPC_PRIVATE, sizeof(struct SharedClock), IPC_CREAT | 0666);
    if (shmId == -1) {
        perror("shmget");
        cleanup_everything();
        return 1;
    }

    fakeClock = (struct SharedClock *)shmat(shmId, NULL, 0);
    if (fakeClock == (void *)-1) {
        fakeClock = NULL;
        perror("shmat");
        cleanup_everything();
        return 1;
    }
    fakeClock->sec = 0;
    fakeClock->nano = 0;
	
//creates message queue
    msgId = msgget(IPC_PRIVATE, IPC_CREAT | 0666);
    if (msgId == -1) {
        perror("msgget");
        cleanup_everything();
        return 1;
    }

    setup_table();

    {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = catch_signal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGALRM, &sa, NULL);
        alarm(60);
    }

    say_both("OSS : starting up with n=%d s=%d t=%.3f i=%.3f logfile=%s\n",
             totalWanted, maxAtOnce, childTimeLimit, launchGapLimit, logName);

//counts live children and set default clock
//reap finished children
//if (aliveKids == 0) and more workers need to be launched and simulated time has reached allowed launch time then launch, computer next launch, continue;
//if children are alive bumpBy = 250000000U / (unsigned int)aliveKids;


    while (!stopNow && (totalLaunched < totalWanted || count_alive_kids() > 0)) {
        int aliveKids = count_alive_kids();
        unsigned int bumpBy = 250000000;

        reap_any_strays();

        if (aliveKids == 0) {
            if (totalLaunched < totalWanted && time_reached(fakeClock->sec, fakeClock->nano, nextLaunchS, nextLaunchN)) {
                launch_one_kid(childTimeLimit, &nextLaunchS, &nextLaunchN);
                put_next_launch_time(&nextLaunchS, &nextLaunchN, launchGapLimit);
                continue;
            }
            add_to_clock(bumpBy);
        } else {
            bumpBy = 250000000U / (unsigned int)aliveKids;
            if (bumpBy == 0) {
                bumpBy = 1;
            }
            add_to_clock(bumpBy);

            {
                int whoIsNext = next_round_robin_spot(lastSpotUsed);
                if (whoIsNext >= 0) {
                    struct MsgBox note;
                    lastSpotUsed = whoIsNext;
                    say_both("OSS: Sending message to worker %d PID %d at time %u:%u\n",
                             whoIsNext, (int)kidTable[whoIsNext].pid, fakeClock->sec, fakeClock->nano);
                    note.mtype = (long)kidTable[whoIsNext].pid;
                    note.stillRunning = 1;
                    note.pid = getpid();
                    if (msgsnd(msgId, &note, sizeof(struct MsgBox) - sizeof(long), 0) == -1) {
                        perror("oss msgsnd");
                        stopNow = 1;
                        break;
                    }
                    totalMessagesFromOss++;

                    if (msgrcv(msgId, &note, sizeof(struct MsgBox) - sizeof(long), 1, 0) == -1) {
                        if (errno == EINTR && stopNow) {
                            break;
                        }
                        perror("oss msgrcv");
                        stopNow = 1;
                        break;
                    }

                    {
                        int replySpot = find_spot_by_pid(note.pid);
                        if (replySpot >= 0) {
                            kidTable[replySpot].messagesSent++;
                            say_both("OSS: Message from worker %d PID %d at time %u:%u\n",
                                     replySpot, (int)note.pid, fakeClock->sec, fakeClock->nano);
                            if (note.stillRunning == 0) {
                                int status;
                                say_both("OSS: Worker %d PID %d is planning to terminate.\n",
                                         replySpot, (int)note.pid);
                                waitpid(note.pid, &status, 0);
                                zero_one_spot(replySpot);
                            }
                        }
                    }
                }
            }
        }

        if (time_reached(fakeClock->sec, fakeClock->nano, nextTableS, nextTableN)) {
            show_table();
            while (time_reached(fakeClock->sec, fakeClock->nano, nextTableS, nextTableN)) {
                unsigned long long whole = (unsigned long long)nextTableN + 500000000ULL;
                nextTableS += (unsigned int)(whole / BILLION);
                nextTableN = (unsigned int)(whole % BILLION);
            }
        }

        while (!stopNow && totalLaunched < totalWanted && count_alive_kids() < maxAtOnce &&
               time_reached(fakeClock->sec, fakeClock->nano, nextLaunchS, nextLaunchN)) {
            if (!launch_one_kid(childTimeLimit, &nextLaunchS, &nextLaunchN)) {
                break;
            }
            put_next_launch_time(&nextLaunchS, &nextLaunchN, launchGapLimit);
        }
    }

    if (stopNow) {
        say_both("OSS : caught signal or timeout. Cleaning up and stopping.\n");
        cleanup_everything();
        return 1;
    }

    say_both("\ nOSS ending report\n");
    say_both("Total processes launched : %d\n", totalLaunched);
    say_both("Total messages sent from oss : %d\n", totalMessagesFromOss);

    cleanup_everything();
    return 0;
}
