#include "libc.h"

/* Section D runtime test: exercises priority/nice, CPU accounting, threads +
 * TLS, futex, semaphores, rlimits, signals, and job control. Every step prints
 * through printf_simple (boot console mirrors to serial under the test
 * harness), so the markers are visible on the host. */

#define SYS_CPUTIME          177
#define RLIMIT_CPU           0
#define RLIMIT_FILES         1
#define RLIMIT_MEMORY        2
#define RLIMIT_TASKS         3
#define RLIMIT_NLIMITS       4

#define SIGHUP 1
#define SIGINT 2
#define SIGQUIT 3
#define SIGUSR1 10
#define SIGUSR2 12
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19

static volatile int g_thread_ran = 0;
static volatile int g_tls_ok = 0;
static volatile int g_handler_ran = 0;
static volatile int g_sem_sync = 0;
static volatile int g_futex_sync = 0;
static uint64_t g_sem_handle;
static uint64_t g_tls_slot __attribute__((aligned(8)));

static void usr1_handler(int sig) __attribute__((unused));
static void usr1_handler(int sig) {
    g_handler_ran = sig;
}

static void thread_entry(long arg) {
    g_thread_ran = (int)arg + 1;
    /* TLS: set the FS base, then read it back through the segment. */
    g_tls_slot = 0x5A5A5A5AUL;
    _syscall(162 /*SYS_SET_TLS*/, (long)&g_tls_slot, 0, 0, 0, 0, 0);
    uint64_t got = 0;
    __asm__ __volatile__("movq %%fs:0, %0" : "=r"(got));
    if (got == 0x5A5A5A5A) g_tls_ok = 1;
    /* Futex-style handshake with the main thread. */
    g_futex_sync = 1;
    _syscall(171 /*SYS_FUTEX*/, (long)&g_futex_sync, 1 /*wake*/, 1, 0, 0, 0);
    /* A thread never returns: there is no caller frame below its entry stack
     * (the kernel iret's straight to the entry point), so `ret` would read the
     * unmapped address just past the mmap'd stack top. */
    exit(0);
}

static void sem_poster(long arg) {
    (void)arg;
    /* Acquire the semaphore, record, release it again: proves wait/post. */
    _syscall(164 /*SYS_SEM_WAIT*/, (long)&g_sem_handle, 0, 0, 0, 0, 0);
    g_sem_sync++;
    _syscall(165 /*SYS_SEM_POST*/, (long)&g_sem_handle, 0, 0, 0, 0, 0);
    exit(0);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    printf_simple("dtest: start\n");

    /* --- D2: nice / priorities --------------------------------------- */
    long n0 = _syscall(150 /*NICE*/, 0, 0, 0, 0, 0, 0);
    long n1 = _syscall(150 /*NICE*/, 5, 0, 0, 0, 0, 0);        /* nicer */
    long gprio = _syscall(151 /*GETPRIORITY*/, 0, 0, 0, 0, 0, 0);
    long sprio = _syscall(152 /*SETPRIORITY*/, 0, 0, gprio - 3, 0, 0, 0);
    printf_simple("dtest: nice %d -> %d, getpriority=%d setpriority=%d\n",
                  (int)n0, (int)n1, (int)gprio, (int)sprio);

    /* --- D10: CPU accounting ----------------------------------------- */
    for (volatile int i = 0; i < 3000000; i++) { }
    long cpu = _syscall(177 /*CPUTIME*/, 1, 0, 0, 0, 0, 0);    /* also logs */
    printf_simple("dtest: cpu_time_ms=%d\n", (int)cpu);

    /* --- D7: threads + TLS (each thread gets its own mmap'd stack) ------ */
    long *stk1 = mmap((void *)0, 65536, 3, 0x22, -1, 0);
    long tid = _syscall(161 /*CLONE*/, 0, (long)(stk1 + 8192), (long)thread_entry, 0, 0, 0);
    printf_simple("dtest: clone tid=%d\n", (int)tid);
    /* Let the new thread run: a pure busy-loop would starve it until this
     * process next enters the scheduler. */
    for (volatile int i = 0; i < 10000 && !g_thread_ran; i++)
        _syscall(11 /*YIELD*/, 0, 0, 0, 0, 0, 0);
    printf_simple("dtest: thread ran=%d tls_ok=%d\n", g_thread_ran, g_tls_ok);

    /* --- D8: futex + semaphore --------------------------------------- */
    _syscall(163 /*SEM_INIT*/, (long)&g_sem_handle, 1, 0, 0, 0, 0);
    _syscall(171 /*FUTEX*/, (long)&g_futex_sync, 0 /*wait*/, 0, 0, 0, 0); /* no-op if already set */
    long *stk2 = mmap((void *)0, 65536, 3, 0x22, -1, 0);
    _syscall(161 /*CLONE*/, 0, (long)(stk2 + 8192), (long)sem_poster, 0, 0, 0);
    for (volatile int i = 0; i < 10000 && !g_sem_sync; i++)
        _syscall(11 /*YIELD*/, 0, 0, 0, 0, 0, 0);
    printf_simple("dtest: semaphore sync=%d futex=%d\n", g_sem_sync, g_futex_sync);

    /* --- D9: rlimits -------------------------------------------------- */
    uint64_t rl[2];
    _syscall(172 /*GETRLIMIT*/, RLIMIT_CPU, (long)rl, 0, 0, 0, 0);
    printf_simple("dtest: rlimit cpu cur=%d max=%d\n", (int)rl[0], (int)rl[1]);
    rl[0] = 600; rl[1] = 600;
    _syscall(173 /*SETRLIMIT*/, RLIMIT_CPU, (long)rl, 0, 0, 0, 0);
    _syscall(172 /*GETRLIMIT*/, RLIMIT_CPU, (long)rl, 0, 0, 0, 0);
    printf_simple("dtest: rlimit cpu after set cur=%d\n", (int)rl[0]);

    /* Files: 3 stdio descriptors already exist, so a limit of 3 leaves no
     * room for another open. */
    rl[0] = 3; rl[1] = 3;
    _syscall(173 /*SETRLIMIT*/, RLIMIT_FILES, (long)rl, 0, 0, 0, 0);
    int fd_limited = open("/bin/dtest", 0);
    rl[0] = 16; rl[1] = 16;
    _syscall(173 /*SETRLIMIT*/, RLIMIT_FILES, (long)rl, 0, 0, 0, 0);
    if (fd_limited >= 0) close(fd_limited);
    printf_simple("dtest: rlimit files open_at_3=%d\n", fd_limited);

    /* Tasks: the caller itself counts as one, so clone must fail at 1. */
    rl[0] = 1; rl[1] = 1;
    _syscall(173 /*SETRLIMIT*/, RLIMIT_TASKS, (long)rl, 0, 0, 0, 0);
    long limited_tid = _syscall(161 /*CLONE*/, 0, (long)(stk2 + 8192),
                                (long)sem_poster, 0, 0, 0);
    rl[0] = 64; rl[1] = 64;
    _syscall(173 /*SETRLIMIT*/, RLIMIT_TASKS, (long)rl, 0, 0, 0, 0);
    printf_simple("dtest: rlimit tasks clone_at_1=%d\n", (int)limited_tid);

    /* Memory: a 1-byte limit fails any growth. */
    rl[0] = 1; rl[1] = 1;
    _syscall(173 /*SETRLIMIT*/, RLIMIT_MEMORY, (long)rl, 0, 0, 0, 0);
    void *limited_map = mmap((void *)0, 65536, 3, 0x22, -1, 0);
    rl[0] = 512ULL * 1024 * 1024; rl[1] = rl[0];
    _syscall(173 /*SETRLIMIT*/, RLIMIT_MEMORY, (long)rl, 0, 0, 0, 0);
    printf_simple("dtest: rlimit mem mmap_at_1=%d\n", (long)limited_map == -1);

    /* --- D5: signals --------------------------------------------------- */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler.sa_handler = usr1_handler;
    _syscall(100 /*SIGACTION*/, SIGUSR1, (long)&sa, 0, 0, 0, 0);
    _syscall(12 /*KILL*/, 0 /*self*/, SIGUSR1, 0, 0, 0, 0);
    for (volatile int i = 0; i < 2000000 && !g_handler_ran; i++) { }
    printf_simple("dtest: signal handler ran=%d\n", g_handler_ran);
    uint32_t blockmask = 1u << SIGUSR1;
    uint32_t oldmask = 0;
    _syscall(102 /*SIGPROCMASK*/, 0 /*BLOCK*/, (long)&blockmask, (long)&oldmask, 0, 0, 0);
    printf_simple("dtest: oldmask=%d\n", (int)oldmask);
    uint32_t unblockmask = 1u << SIGUSR1;
    _syscall(102 /*SIGPROCMASK*/, 1 /*UNBLOCK*/, (long)&unblockmask, 0, 0, 0, 0);

    /* --- D4: job control ---------------------------------------------- */
    long pg = _syscall(156 /*GETPGRP*/, 0, 0, 0, 0, 0, 0);
    long sid = _syscall(158 /*GETSID*/, 0, 0, 0, 0, 0, 0);
    /* A session leader may not move itself into another group: EPERM. */
    long self_pg = _syscall(155 /*SETPGID*/, 0, pg, 0, 0, 0, 0);
    printf_simple("dtest: pgrp=%d sid=%d self_setpgid=%d\n",
                  (int)pg, (int)sid, (int)self_pg);

    /* A plain child inherits the session, so it CAN join the parent's group. */
    pid_t child = fork();
    if (child == 0) {
        long moved = _syscall(155 /*SETPGID*/, 0, pg, 0, 0, 0, 0);
        long cpg = _syscall(156 /*GETPGRP*/, 0, 0, 0, 0, 0, 0);
        printf_simple("dtest: child setpgid=%d pgrp=%d\n", (int)moved, (int)cpg);
        exit(moved == 0 ? 0 : 1);
    }
    int status = -1;
    long w = _syscall(160 /*WAITPID*/, (long)child, (long)&status, 0, 0, 0, 0);
    printf_simple("dtest: waitpid child=%d ret=%d status=%d\n",
                  (int)child, (int)w, status);

    /* --- D6: waitpid with no children left: expect -ECHILD/-1 ---------- */
    status = -1;
    long w2 = _syscall(160 /*WAITPID*/, -1, (long)&status, 0, 0, 0, 0);
    printf_simple("dtest: waitpid no-child ret=%d status=%d\n", (int)w2, status);

    printf_simple("dtest: done\n");
    return 0;
}