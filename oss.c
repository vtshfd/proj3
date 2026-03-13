
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>


//Clock
typedef struct {
    unsigned int sec;
    unsigned int nano;
} shmclock_t;


//PCB Table
typedef struct {
    int occupied;    
    pid_t pid;               
    unsigned int startSeconds;
    unsigned int startNano;
    unsigned int endingTimeSeconds;
    unsigned int endingTimeNano;
} PCB;

#define PCB_TABLE_SIZE 20

static PCB processTable[PCB_TABLE_SIZE];



static int g_shm_id = -1;
static shmclock_t* g_clock = NULL;
static volatile sig_atomic_t g_terminate_now = 0;

static void on_signal(int sig) {
    (void)sig;
    g_terminate_now = 1;
}

static void detach_and_remove_shm(void) {
    if (g_clock && g_clock != (void*)-1) {
        shmdt(g_clock);
        g_clock = NULL;
    }
    if (g_shm_id != -1) {
        shmctl(g_shm_id, IPC_RMID, NULL);
        g_shm_id = -1;
    }
}

static void kill_all_children(void) {
    for (int i = 0; i < PCB_TABLE_SIZE; i++) {
        if (processTable[i].occupied && processTable[i].pid > 0) {
            kill(processTable[i].pid, SIGTERM);
        }
    }



    int status = 0;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        (void)pid;
    }
}


static inline int time_ge(unsigned int s1, unsigned int n1, unsigned int s2, unsigned int n2) {
    return (s1 > s2) || (s1 == s2 && n1 >= n2);
}

static inline void normalize_time(unsigned int* s, unsigned int* n) {
    if (*n >= 1000000000U) {
        *s += *n / 1000000000U;
        *n = *n % 1000000000U;
    }
}

static inline void add_time(unsigned int s1, unsigned int n1,
                            unsigned int s2, unsigned int n2,
                            unsigned int* outS, unsigned int* outN) {
    *outS = s1 + s2;
    *outN = n1 + n2;
    normalize_time(outS, outN);
}

static void increment_clock_by(unsigned int incNano) {
    g_clock->nano += incNano;
    normalize_time(&g_clock->sec, &g_clock->nano);
}


static void print_process_table(void) {
    printf("OSS PID:%d SysClockS:%u SysclockNano:%u\n", (int)getpid(), g_clock->sec, g_clock->nano);
    printf("Process Table:\n");
    printf("Entry Occupied PID StartS StartN EndingTimeS EndingTimeNano\n");

    for (int i = 0; i < PCB_TABLE_SIZE; i++) {
        if (processTable[i].occupied) {
            printf("%d 1 %d %u %u %u %u\n",
                   i,
                   (int)processTable[i].pid,
                   processTable[i].startSeconds,
                   processTable[i].startNano,
                   processTable[i].endingTimeSeconds,
                   processTable[i].endingTimeNano);
        } else {
            printf("%d 0 0 0 0 0 0\n", i);
        }
    }
    fflush(stdout);
}

static int find_free_pcb_slot(void) {
    for (int i = 0; i < PCB_TABLE_SIZE; i++) {
        if (!processTable[i].occupied) return i;
    }
    return -1;
}

static int find_pcb_by_pid(pid_t pid) {
    for (int i = 0; i < PCB_TABLE_SIZE; i++) {
        if (processTable[i].occupied && processTable[i].pid == pid) return i;
    }
    return -1;
}

// ---------------------------
// Worker duration helper
// ---------------------------

static void float_to_sec_nano(double seconds, unsigned int* outS, unsigned int* outN) {
    if (seconds < 0.0) seconds = 0.0;

    unsigned int s = (unsigned int)seconds;
    double frac = seconds - (double)s;
    unsigned int n = (unsigned int)(frac * 1000000000.0);

    // Guard against rounding overflow
    if (n >= 1000000000U) {
        s += 1;
        n -= 1000000000U;
    }

    *outS = s;
    *outN = n;
}

static void random_duration_upto(unsigned int maxS, unsigned int maxN,
                                unsigned int* durS, unsigned int* durN) {
    // If max is 0,0 then force minimum of 0,1
    if (maxS == 0U && maxN == 0U) {
        *durS = 0U;
        *durN = 1U;
        return;
    }

    unsigned int s = 0U;
    unsigned int n = 0U;

    if (maxS > 0U) {
        s = (unsigned int)(rand() % (int)(maxS + 1U));
    }

    if (s == maxS) {
        // Must be <= maxN
        if (maxN > 0U) n = (unsigned int)(rand() % (int)(maxN + 1U));
        else n = 0U;
    } else {
        n = (unsigned int)(rand() % 1000000000);
    }

    if (s == 0U && n == 0U) n = 1U;

    *durS = s;
    *durN = n;
}

static int launch_worker(unsigned int maxDurS, unsigned int maxDurN, int* outSlot) {
    int slot = find_free_pcb_slot();
    if (slot < 0) return -1;

    // Record time right before fork
    unsigned int startS = g_clock->sec;
    unsigned int startN = g_clock->nano;

    unsigned int durS = 0, durN = 0;
    random_duration_upto(maxDurS, maxDurN, &durS, &durN);

    unsigned int endS = 0, endN = 0;
    add_time(startS, startN, durS, durN, &endS, &endN);

    pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }

    if (pid == 0) {
        // Child: exec worker
        char sBuf[32], nBuf[32];
        snprintf(sBuf, sizeof(sBuf), "%u", durS);
        snprintf(nBuf, sizeof(nBuf), "%u", durN);
        execl("./worker", "worker", sBuf, nBuf, (char*)NULL);
        perror("execl(./worker) failed");
        _exit(1);
    }

    // Parent: fill PCB
    processTable[slot].occupied = 1;
    processTable[slot].pid = pid;
    processTable[slot].startSeconds = startS;
    processTable[slot].startNano = startN;
    processTable[slot].endingTimeSeconds = endS;
    processTable[slot].endingTimeNano = endN;

    *outSlot = slot;
    return 0;
}

static void usage(const char* prog) {
    printf("%s [-h] [-n proc] [-s simul] [-t timelimitForChildren] [-i intervalInSecondsToLaunchChildren]\n", prog);
    printf("-h        print help and quit\n");
    printf("-n proc   total workers to launch\n");
    printf("-s simul  max workers in system at once (<=20)\n");
    printf("-t time   max simulated time a worker may run (float seconds, e.g., 4.5)\n");
    printf("-i intvl  minimum simulated interval between launches (float seconds, e.g., 0.2)\n");
    printf("Example: %s -n 5 -s 3 -t 4.5 -i 0.2\n", prog);
}

int main(int argc, char* argv[]) {
    int n = 5;           // total workers
    int s = 3;           // max simultaneous
    double t = 1.0;      // max worker duration in seconds (simulated)
    double interval = 0.0; // min launch interval (simulated)

    int opt;
    while ((opt = getopt(argc, argv, "hn:s:t:i:")) != -1) {
        switch (opt) {
            case 'h':
                usage(argv[0]);
                return 0;
            case 'n':
                n = atoi(optarg);
                break;
            case 's':
                s = atoi(optarg);
                break;
            case 't':
                t = atof(optarg);
                break;
            case 'i':
                interval = atof(optarg);
                break;
            default:
                usage(argv[0]);
                return 1;
        }
    }

    if (n < 0 || s <= 0 || s > PCB_TABLE_SIZE || t < 0.0 || interval < 0.0) {
        fprintf(stderr, "Invalid arguments. Ensure: n>=0, 1<=s<=20, t>=0, i>=0\n");
        return 1;
    }

    printf("OSS starting, PID:%d PPID:%d\n", (int)getpid(), (int)getppid());
    printf("Called with:\n");
    printf("-n %d\n", n);
    printf("-s %d\n", s);
    printf("-t %g\n", t);
    printf("-i %g\n", interval);
    fflush(stdout);

    // Seed randomness for worker durations
    srand((unsigned int)(getpid() ^ time(NULL)));

    // Signals: ctrl-c and real-time 60 second timeout
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGALRM, &sa, NULL);
    alarm(60);

    // Create shared memory clock
    key_t key = ftok("Makefile", 'C');
    if (key == (key_t)-1) {
        perror("ftok(Makefile) failed");
        return 1;
    }

    g_shm_id = shmget(key, sizeof(shmclock_t), IPC_CREAT | 0666);
    if (g_shm_id == -1) {
        perror("shmget failed");
        return 1;
    }

    g_clock = (shmclock_t*)shmat(g_shm_id, NULL, 0);
    if (g_clock == (void*)-1) {
        perror("shmat failed");
        g_clock = NULL;
        detach_and_remove_shm();
        return 1;
    }

    // Initialize clock
    g_clock->sec = 0U;
    g_clock->nano = 0U;

    // Init PCB table
    memset(processTable, 0, sizeof(processTable));

    // Convert -t and -i to max duration and interval times
    unsigned int maxDurS = 0U, maxDurN = 0U;
    float_to_sec_nano(t, &maxDurS, &maxDurN);

    unsigned int intervalS = 0U, intervalN = 0U;
    float_to_sec_nano(interval, &intervalS, &intervalN);

    // Loop state
    int totalLaunched = 0;
    int active = 0;

    unsigned int nextLaunchS = 0U, nextLaunchN = 0U; // allow immediate
    unsigned int nextPrintS = 0U, nextPrintN = 500000000U; // 0.5 sec

    // Sum of actual run-times (based on when oss detects termination)
    unsigned long long totalRunNano = 0ULL;

    // Clock increment per loop (10ms suggested)
    const unsigned int INC_NANO = 10000000U;

    while ((totalLaunched < n || active > 0) && !g_terminate_now) {
        // Advance simulated time
        increment_clock_by(INC_NANO);

        // Print process table every 0.5 simulated seconds
        while (time_ge(g_clock->sec, g_clock->nano, nextPrintS, nextPrintN)) {
            print_process_table();
            add_time(nextPrintS, nextPrintN, 0U, 500000000U, &nextPrintS, &nextPrintN);
        }

        // Reap terminated children (nonblocking)
        int status = 0;
        pid_t donePid;
        while ((donePid = waitpid(-1, &status, WNOHANG)) > 0) {
            int idx = find_pcb_by_pid(donePid);
            if (idx >= 0) {
                // Compute run time as (now - start)
                unsigned int curS = g_clock->sec;
                unsigned int curN = g_clock->nano;

                unsigned long long startNS = (unsigned long long)processTable[idx].startSeconds * 1000000000ULL +
                                             (unsigned long long)processTable[idx].startNano;
                unsigned long long curNS = (unsigned long long)curS * 1000000000ULL + (unsigned long long)curN;
                if (curNS >= startNS) totalRunNano += (curNS - startNS);

                processTable[idx].occupied = 0;
                processTable[idx].pid = 0;
                active--;
            }
        }

        // Launch new worker if allowed
        if (totalLaunched < n && active < s && time_ge(g_clock->sec, g_clock->nano, nextLaunchS, nextLaunchN)) {
            int slot = -1;
            if (launch_worker(maxDurS, maxDurN, &slot) == 0) {
                totalLaunched++;
                active++;

                // Set next launch time
                add_time(g_clock->sec, g_clock->nano, intervalS, intervalN, &nextLaunchS, &nextLaunchN);
            }
        }

        // If waitpid had an error other than "no children", we can break
        if (donePid < 0 && errno != ECHILD) {
            // ECHILD just means no children at the moment
            // Other errors are unexpected
            // (Note: donePid here is from last waitpid call above)
        }
    }

    if (g_terminate_now) {
        fprintf(stderr, "OSS PID:%d terminating early (signal/timeout). Cleaning up...\n", (int)getpid());
        kill_all_children();
    }

    // Final reap (blocking not required, but ensure no zombies)
    int status = 0;
    while (waitpid(-1, &status, WNOHANG) > 0) {
    }

    // Report
    unsigned int totalS = (unsigned int)(totalRunNano / 1000000000ULL);
    unsigned int totalN = (unsigned int)(totalRunNano % 1000000000ULL);

    printf("OSS PID:%d Terminating\n", (int)getpid());
    printf("%d workers were launched and terminated\n", totalLaunched);
    printf("Workers ran for a combined time of %u seconds %u nanoseconds.\n", totalS, totalN);
    fflush(stdout);

    detach_and_remove_shm();
    return 0;
}
fe

