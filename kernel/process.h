#ifndef PROCESS_H
#define PROCESS_H

#include "../include/types.h"
#include "../include/system.h"
#include "paging.h"

#define MAX_PROCESSES    256
#define MAX_OPEN_FILES   16
#define PROCESS_NAME_LEN 32
#define KERNEL_STACK_SIZE 65536
#define USER_STACK_SIZE   32768
#define USER_STACK_TOP    0xBFFFF000
#define USER_STACK_BOTTOM (USER_STACK_TOP - USER_STACK_SIZE)
/* Fixed user VA of the per-process signal-return trampoline page. Mapped
 * executable (not NX) into every user address space at creation. */
#define USER_SIGTRAMP_VA   0x70000000ULL

/* Process states */
typedef enum {
    PROC_UNUSED = 0,
    PROC_CREATED,
    PROC_READY,
    PROC_RUNNING,
    PROC_BLOCKED,
    PROC_SLEEPING,
    PROC_ZOMBIE,
    PROC_DEAD,
    /* D4 job control: stopped by SIGSTOP/SIGTSTP/SIGTTIN/SIGTTOU and left off
     * every ready list until SIGCONT. Appended last so the numeric values of
     * the states above never move. */
    PROC_STOPPED
} process_state_t;

/* CPU context saved during context switch */
typedef struct cpu_context {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t rbx;
    uint64_t rbp;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rsp;
    uint64_t rip;
    uint64_t rflags;
    uint64_t padding[5]; /* 40 bytes padding so fpu starts at 64-byte-aligned offset 128 */
    uint8_t  fpu[1024] __attribute__((aligned(64)));
} __attribute__((aligned(64))) cpu_context_t;

/* Full register state for interrupt returns */
typedef struct trap_frame {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11;
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rax;
    uint64_t rbx;
    uint64_t rcx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t rip;
    uint64_t cs;
    uint64_t ss;
    uint64_t error_code;
    uint64_t int_no;
} trap_frame_t;

/* File descriptor */
typedef struct file_descriptor {
    struct vfs_node *node;
    uint64_t         offset;
    uint32_t         flags;
    int              in_use;
} file_descriptor_t;

/* Shared address space (D7): a thread group owns one page directory plus all
 * the user frames mapped through it. Every task in the group holds a
 * reference; the directory is torn down by whichever task releases last, so a
 * leader exiting (or being reaped) can never free the space out from under a
 * still-running thread. */
typedef struct address_space {
    page_directory_t *page_dir;
    int               refs;
} address_space_t;

/* Process Control Block */
typedef struct process {
    /* Identity */
    pid_t            pid;
    pid_t            ppid;
    char             name[PROCESS_NAME_LEN];
    process_state_t  state;

    /* CPU state */
    cpu_context_t    context;         /* Saved registers for switching */
    trap_frame_t    *trap_frame;      /* Saved user-mode registers */
    uint64_t         kernel_stack;    /* Top of kernel stack */
    uint64_t         kernel_stack_base;
    bool             stack_guard_reported; /* overflow logged once */
    bool             is_user;         /* Ring-3: needs TSS/syscall stacks + VMA cleanup */

    /* Memory */
    page_directory_t *page_dir;
    address_space_t  *mm;             /* shared by every task in a thread group */
    uint64_t         heap_start;
    uint64_t         heap_end;

    /* Scheduling */
    uint32_t         priority;        /* 0 = highest */
    uint32_t         time_slice;      /* Remaining ticks */
    uint32_t         total_time;      /* Total CPU time used */
    uint32_t         sleep_until;     /* Wake-up tick count */
    int              nice;            /* D2: -20..19, feeds the dynamic priority */
    uint64_t         cpu_ticks;       /* D10: scheduler ticks on this task */
    uint64_t         cpu_time_ms;     /* D10: derived wall-CPU time */
    uint64_t         cpu_affinity;    /* D11: bitmask of allowed CPUs */
    /* Real-time scheduling extensions */
    int              sched_policy;    /* SCHED_OTHER=0, SCHED_FIFO=1, SCHED_RR=2, SCHED_DEADLINE=6 */
    uint64_t         runtime_deadline;/* For SCHED_DEADLINE: absolute deadline (ticks) */
    uint64_t         runtime_budget;  /* For SCHED_DEADLINE: remaining budget (ticks) */
    uint64_t         period;          /* For SCHED_DEADLINE: period in ticks */
    uint64_t         original_priority;/* Saved priority for priority inheritance */
    pid_t            priority_owner;  /* PID holding a mutex we're inheriting for */
    struct process  *priority_chain;  /* Linked list for priority inheritance chain */

    /* Resource limits (D9), indexed by RLIMIT_* */
    uint64_t         rlimits[RLIMIT_NLIMITS];

    /* Current working directory */
    char             cwd[256];

    /* Job control (D4) */
    pid_t            pgrp;            /* process group */
    pid_t            session;         /* session id */
    pid_t            tty_pgrp;        /* foreground process group of the ctty */

    /* Threads (D7) */
    pid_t            tid;             /* thread id (== pid for group leaders) */
    pid_t            tgid;            /* thread-group leader pid */
    bool             is_thread;
    uint64_t         tls_base;        /* FS base for user TLS */
    void            *thread_entry;    /* kernel-thread entry */

    /* File descriptors */
    file_descriptor_t fd_table[MAX_OPEN_FILES];

    /* Controlling virtual terminal. Console reads/writes for this process go
     * to this vty, which is either the boot console or a window's terminal. */
    struct vtty     *vtty;

    /* Signals */
    uint32_t         pending_signals;
    uint32_t         signal_mask;
    struct sigaction sig_actions[NSIGNALS];

    /* Exit */
    int              exit_code;

    /* wait(): pid being waited for (0 = none, -1 = any child) */
    pid_t            wait_child;

    /* Security credentials & sandbox (Level 10) */
    uint32_t         uid;
    uint32_t         gid;
    uint32_t         euid;
    uint32_t         egid;
    uint32_t         suid;
    uint32_t         sgid;
    uint32_t         sandbox_caps;
    uint32_t         sandbox_locked;

    /* Linked list pointers for scheduler queues */
    struct process  *next;
    struct process  *prev;
    int              in_queue;        /* Already enqueued on the ready list */
} process_t;

/* Process management API */
void       process_init(void);
process_t *process_create_kernel(const char *name, void (*entry)(void));
process_t *process_create_user(const char *name, const uint8_t *elf_data, uint64_t elf_size);
process_t *process_create_user_with_args(const char *name, const uint8_t *elf_data, uint64_t elf_size,
                                         int argc, const char **argv, const char **envp);
void       process_destroy(process_t *proc);
void       process_exit(int code);
void       process_yield(void);
void       process_sleep(uint32_t ms);
void       process_block(process_t *proc);
void       process_unblock(process_t *proc);
process_t *process_get_current(void);
/* Shared address-space lifetime (D7 threads). */
address_space_t *address_space_create(page_directory_t *dir);
void       address_space_retain(address_space_t *mm);
void       address_space_release(address_space_t *mm);
/* Table access for subsystems that scan all processes (OOM, swap). */
process_t *process_table_get(int index);
int process_table_capacity(void);
process_t *process_get_by_pid(pid_t pid);
/* Rebind every process controlling vty `from` onto `to` (terminal teardown). */
void process_rebind_vtty(struct vtty *from, struct vtty *to);
/* Verify the guard page below a process's kernel stack (context switch). */
void process_stack_guard_check(process_t *p);
pid_t      process_fork(registers_t *frame);
int        process_exec(const char *path, const char **argv);
int        process_wait(pid_t pid, int *status);
int        process_kill(pid_t pid, int signal);
uint32_t   process_count(void);
void       process_dump_all(void);

/* File descriptor operations */
int        process_alloc_fd(process_t *proc);
void       process_free_fd(process_t *proc, int fd);

/* Credential syscalls (178-186) */
uint32_t   process_getuid(void);
int        process_setuid(uint32_t uid);
uint32_t   process_getgid(void);
int        process_setgid(uint32_t gid);
uint32_t   process_geteuid(void);
uint32_t   process_getegid(void);
int        process_elevate(const char *username, const char *password);
int        process_sandbox_entry(uint32_t caps);
int        process_perm_request(const char *app, uint32_t resource);

/* Working directory */
const char *process_get_cwd(process_t *proc);
void        process_set_cwd(process_t *proc, const char *path);

#endif
