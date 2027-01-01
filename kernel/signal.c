/* Section D5: POSIX-ish signal delivery plus the D4 job-control syscalls that
 * hang off it (setpgid/setsid/killpg and the stop/continue dispositions).
 *
 * Delivery model
 * --------------
 * signal_send() only records intent. Everything that can change a process's
 * liveness without a return-to-user point (SIGKILL, SIGSEGV, the stop signals,
 * SIGCONT) is applied to the target's state right away; every other signal only
 * sets a pending bit and makes a blocked/sleeping target runnable again.
 * signals_maybe_deliver() runs at the end of syscall_dispatch() and, with the
 * interrupted user frame in hand, either runs the installed handler — by
 * rebuilding the user stack so `ret` lands on the sigreturn trampoline that
 * process.c maps into every user address space — or takes the default
 * disposition.
 *
 * The kernel never dereferences a user pointer directly: every user-memory
 * access goes through copy_from_user()/copy_to_user() (STAC/CLAC, range
 * checked) with the target's page directory active.
 */
#include "signal.h"
#include "process.h"
#include "syscall.h"
#include "paging.h"
#include "scheduler.h"
#include "security.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../include/system.h"

#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

/* User address space band (security.c keeps the same numbers): below it the
 * kernel identity map, above it the higher-half alias. */
#define SIG_USER_MIN 0x40000000ULL
#define SIG_USER_MAX 0xFFFF800000000000ULL

/* The signal frame is a return slot, a full registers_t and the saved mask. */
typedef struct signal_frame {
    uint64_t     ret_slot;
    registers_t  saved;
    uint64_t     saved_mask;
} signal_frame_t;

_Static_assert(SIGFRAME_MASK_OFF == SIGFRAME_REGS_OFF + 176,
               "signal frame mask offset must follow the saved registers_t");
_Static_assert(sizeof(registers_t) == 176, "registers_t layout changed");
_Static_assert(sizeof(signal_frame_t) == SIGFRAME_TOTAL,
               "signal frame layout changed");

extern process_t process_table[MAX_PROCESSES];

int  process_kill_signal(pid_t pid, int signum);
extern void process_wake_waiters(process_t *proc);

/* sigsuspend is interrupted by definition, so it reports EINTR. syscall.h has
 * no EINTR of its own; the value is the traditional one. */
#define SIG_EINTR 4

void signal_init(void) {
    kprintf("[SIGNAL] Signal subsystem initialized\n");
}

/* ------------------------------------------------------------------ *
 * default dispositions
 * ------------------------------------------------------------------ */

static bool sig_terminates(int signum) {
    switch (signum) {
    case SIGHUP:   case SIGINT:  case SIGQUIT: case SIGILL:  case SIGTRAP:
    case SIGABRT:  case SIGBUS:  case SIGFPE:  case SIGKILL: case SIGSEGV:
    case SIGPIPE:  case SIGALRM: case SIGTERM: case SIGUSR1: case SIGUSR2:
        return true;
    default:
        return false;
    }
}

static bool sig_stops(int signum) {
    switch (signum) {
    case SIGSTOP: case SIGTSTP: case SIGTTIN: case SIGTTOU:
        return true;
    default:
        return false;
    }
}

static bool sig_handler_is_user(void *handler) {
    uintptr_t h = (uintptr_t)handler;
    return h >= SIG_USER_MIN && h < SIG_USER_MAX;
}

static uint32_t sig_unblockable(void) {
    return (1u << SIGKILL) | (1u << SIGSTOP);
}

/* Lowest set bit of a non-zero signal word, or 0. */
static int sig_lowest(uint32_t bits) {
    int signum = 1;
    while (signum < NSIGNALS && !(bits & (1u << signum))) signum++;
    return (signum < NSIGNALS) ? signum : 0;
}

/* ------------------------------------------------------------------ *
 * job-control state transitions
 * ------------------------------------------------------------------ */

/* Stop `proc`: it leaves every ready list and stays out until SIGCONT. The
 * parent gets SIGCHLD plus a wakeup if it is blocked in wait(). */
static void sig_stop_process(process_t *proc, int signum) {
    if (!proc || proc->pid == 0) return;
    if (proc->state == PROC_UNUSED || proc->state == PROC_DEAD ||
        proc->state == PROC_ZOMBIE) return;

    proc->state = PROC_STOPPED;
    proc->exit_code = WSTOPPED_STATUS(signum);
    scheduler_remove(proc);

    process_t *parent = process_get_by_pid(proc->ppid);
    if (parent) parent->pending_signals |= (1u << SIGCHLD);
    process_wake_waiters(proc);
}

/* Resume a stopped process. SIGCONT is also queued so an installed handler for
 * it still runs at the process's next return-to-user point. */
static void sig_continue_process(process_t *proc) {
    if (!proc || proc->pid == 0) return;
    bool was_stopped = (proc->state == PROC_STOPPED);

    if (was_stopped) {
        proc->state = PROC_READY;
        proc->exit_code = WCONTINUED_STATUS;
        scheduler_add(proc);
        process_t *parent = process_get_by_pid(proc->ppid);
        if (parent) parent->pending_signals |= (1u << SIGCHLD);
    }
    proc->pending_signals |= (1u << SIGCONT);
    process_wake_waiters(proc);
}

/* ------------------------------------------------------------------ *
 * send
 * ------------------------------------------------------------------ */

int signal_send(pid_t pid, int signum) {
    if (signum < 1 || signum >= NSIGNALS) return -EINVAL;

    process_t *proc = process_get_by_pid(pid);
    if (!proc) return -ESRCH;
    /* The idle task is not a signal target. */
    if (proc->pid == 0) return -EPERM;
    if (proc->state == PROC_UNUSED || proc->state == PROC_DEAD) return -ESRCH;
    if (proc->state == PROC_ZOMBIE) return 0;   /* accepted; already dying */

    /* Neither SIGKILL nor SIGSEGV can be caught, blocked or deferred: take the
     * process out now so a target parked in a kernel wait cannot survive. */
    if (signum == SIGKILL || signum == SIGSEGV)
        return process_kill_signal(proc->pid, signum);

    if (sig_stops(signum)) { sig_stop_process(proc, signum); return 0; }
    if (signum == SIGCONT)  { sig_continue_process(proc); return 0; }

    /* Discarded by disposition: never queue it. */
    if (proc->sig_actions[signum].sa_handler.sa_handler == SIG_IGN) return 0;

    proc->pending_signals |= (1u << signum);

    /* A blocked or sleeping target must get a chance to notice: put it back on
     * a ready list so it reaches a return-to-user point and takes the signal. */
    if (proc->state == PROC_BLOCKED || proc->state == PROC_SLEEPING)
        process_unblock(proc);

    return 0;
}

int sig_kill_common(pid_t pid, int signum) {
    if (signum < 1 || signum >= NSIGNALS) return -EINVAL;

    if (pid > 0) return signal_send(pid, signum);

    process_t *me = process_get_current();

    /* kill(-1, sig): every process but the caller (and never the idle task). */
    if (pid == -1) {
        int sent = 0;
        for (int i = 0; i < MAX_PROCESSES; i++) {
            process_t *p = process_table_get(i);
            if (!p || p->pid == 0) continue;
            if (p == me) continue;
            if (p->state == PROC_UNUSED) continue;
            if (signal_send(p->pid, signum) == 0) sent = 1;
        }
        return sent ? 0 : -ESRCH;
    }

    /* kill(0, sig) = the caller's group; kill(-n, sig) = group n. */
    pid_t pgid = (pid == 0) ? (me ? me->pgrp : 1) : -pid;
    int sent = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = process_table_get(i);
        if (!p || p->pid == 0) continue;
        if (p->state == PROC_UNUSED) continue;
        if (p->pgrp != pgid) continue;
        if (signal_send(p->pid, signum) == 0) sent = 1;
    }
    return sent ? 0 : -ESRCH;
}

int sig_killpg_common(pid_t pgrp, int signum) {
    if (signum < 1 || signum >= NSIGNALS) return -EINVAL;

    int sent = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = process_table_get(i);
        if (!p || p->pid == 0) continue;
        if (p->state == PROC_UNUSED) continue;
        if (p->pgrp != pgrp) continue;
        if (signal_send(p->pid, signum) == 0) sent = 1;
    }
    return sent ? 0 : -ESRCH;
}

/* ------------------------------------------------------------------ *
 * delivery
 * ------------------------------------------------------------------ */

/* True when every page the frame will touch is mapped in `dir`. A signal on a
 * process whose stack is not there yet must never write into it. */
static bool sig_stack_mapped(page_directory_t *dir, uint64_t addr, uint64_t len) {
    if (!dir) return false;
    if (addr < SIG_USER_MIN || addr + len > SIG_USER_MAX) return false;
    if (!paging_get_physical_in_dir(dir, addr)) return false;
    if (!paging_get_physical_in_dir(dir, addr + len - 1)) return false;
    return true;
}

/* Take the default action for `signum` on `proc`. */
static void sig_default_action(process_t *proc, int signum) {
    if (sig_terminates(signum)) {
        process_kill_signal(proc->pid, signum);
        return;
    }
    if (sig_stops(signum)) {
        sig_stop_process(proc, signum);
        /* Stopping the caller here must not fall through to the syscall return
         * path (that would run it again in user mode): switch away and only
         * come back once SIGCONT re-queues it. */
        if (proc == process_get_current()) scheduler_schedule();
        return;
    }
    /* SIGCHLD/SIGURG/SIGWINCH/SIGCONT (and anything unclassified) are dropped. */
}

void signal_deliver(process_t *proc, registers_t *regs) {
    if (!proc || !regs || !proc->is_user) return;

    uint32_t pending = proc->pending_signals & ~proc->signal_mask;
    if (!pending) return;

    int signum = sig_lowest(pending);
    if (signum <= 0) return;

    struct sigaction *action = &proc->sig_actions[signum];
    void *handler = action->sa_handler.sa_handler;

    /* SIGKILL and SIGSTOP are never caught, whatever sigaction stored. */
    if (signum == SIGKILL || signum == SIGSTOP) {
        proc->pending_signals &= ~(1u << signum);
        sig_default_action(proc, signum);
        return;
    }

    if (handler == SIG_IGN) {
        proc->pending_signals &= ~(1u << signum);
        return;
    }

    if (handler == SIG_DFL || !sig_handler_is_user(handler)) {
        proc->pending_signals &= ~(1u << signum);
        sig_default_action(proc, signum);
        return;
    }

    /* Handler delivery: carve a fresh frame out of the user stack below the
     * interrupted one. `ret` from the handler pops ret_slot (the trampoline
     * address), so the stub runs with rdi = &frame.saved.
     * The return slot sits at frame_rsp and the handler is entered with
     * rsp == frame_rsp, so frame_rsp must be 8 mod 16: that is exactly what a
     * real `call` leaves behind and a handler compiled for the SysV ABI relies
     * on it (SSE spills in its prologue assume that alignment). */
    uint64_t old_rsp = regs->rsp;
    if (old_rsp < SIG_USER_MIN + SIGFRAME_TOTAL + 256) return;

    uint64_t frame_rsp = ((old_rsp - SIGFRAME_TOTAL - 128) & ~15ULL) - 8;
    if (!sig_stack_mapped(proc->page_dir, frame_rsp, SIGFRAME_TOTAL)) return;

    signal_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.ret_slot = USER_SIGTRAMP_VA;
    frame.saved = *regs;
    frame.saved_mask = (uint64_t)proc->signal_mask;

    page_directory_t *old_dir = paging_get_active();
    if (proc->page_dir) paging_switch_directory(proc->page_dir);
    bool ok = copy_to_user((void *)(uintptr_t)frame_rsp, &frame, sizeof(frame)) == 0;
    if (proc->page_dir) paging_switch_directory(old_dir);
    if (!ok) return;   /* stack unusable: leave the signal pending */

    regs->rip = (uint64_t)(uintptr_t)handler;
    regs->rsp = frame_rsp;
    regs->rdi = (uint64_t)signum;
    regs->rsi = 0;
    regs->rdx = 0;

    /* The signal is masked for the duration of the handler unless SA_NODEFER;
     * the mask the handler must restore travels in the frame. */
    if (!(action->sa_flags & SA_NODEFER))
        proc->signal_mask |= (1u << signum);
    proc->signal_mask &= ~sig_unblockable();

    if (action->sa_flags & SA_RESETHAND)
        action->sa_handler.sa_handler = SIG_DFL;

    proc->pending_signals &= ~(1u << signum);
}

void signals_maybe_deliver(registers_t *regs) {
    if (!regs) return;
    process_t *cur = process_get_current();
    if (!cur || !cur->is_user) return;
    if (!(cur->pending_signals & ~cur->signal_mask)) return;
    signal_deliver(cur, regs);
}

void signal_check_current(void) {
    signals_maybe_deliver(g_current_regs);
}

void signal_deliver_on_exit(process_t *proc, registers_t *regs) {
    signal_deliver(proc, regs);
}

/* ------------------------------------------------------------------ *
 * syscalls: sigaction / sigprocmask / sigreturn
 * ------------------------------------------------------------------ */

int sys_sigaction(int signum, const struct sigaction *act, struct sigaction *oldact) {
    if (signum < 1 || signum >= NSIGNALS) return -EINVAL;
    if (signum == SIGKILL || signum == SIGSTOP) return -EINVAL; /* not catchable */

    process_t *proc = process_get_current();
    if (!proc) return -ESRCH;

    struct sigaction *slot = &proc->sig_actions[signum];
    /* `act`/`oldact` are kernel-side copies prepared by the syscall wrapper;
     * user-memory copies (and their SMAP-safe helpers) live there. */
    if (oldact) *oldact = *slot;

    if (act) {
        struct sigaction newact = *act;
        void *handler = newact.sa_handler.sa_handler;
        if (handler != SIG_DFL && handler != SIG_IGN && !sig_handler_is_user(handler))
            return -EFAULT;
        newact.sa_mask &= ~sig_unblockable();
        *slot = newact;
    }
    return 0;
}

int32_t sig_sys_sigaction(uint64_t signum, uint64_t handler, uint64_t mask, uint64_t flags,
                          uint64_t a5, uint64_t a6) {
    (void)a5; (void)a6;
    if (signum < 1 || signum >= NSIGNALS) return -EINVAL;

    process_t *proc = process_get_current();
    if (!proc) return -ESRCH;

    void *h = (void *)(uintptr_t)handler;
    if (h != SIG_DFL && h != SIG_IGN && !sig_handler_is_user(h)) return -EFAULT;

    struct sigaction *slot = &proc->sig_actions[signum];
    slot->sa_handler.sa_handler = (sighandler_t)(uintptr_t)handler;
    slot->sa_flags = (uint32_t)flags;
    slot->sa_mask = (uint32_t)mask & ~sig_unblockable();
    return 0;
}

int sys_sigprocmask(int how, const uint32_t *set, uint32_t *oldset) {
    process_t *proc = process_get_current();
    if (!proc) return -ESRCH;
    if (how > SIG_SETMASK) return -EINVAL;

    /* set/oldset are kernel-side copies prepared by the syscall wrapper. */
    if (oldset) *oldset = proc->signal_mask;

    if (set) {
        uint32_t mask = *set;
        switch (how) {
        case SIG_BLOCK:   proc->signal_mask |=  mask; break;
        case SIG_UNBLOCK: proc->signal_mask &= ~mask; break;
        default:          proc->signal_mask  =  mask; break;
        }
        proc->signal_mask &= ~sig_unblockable();
    }
    return 0;
}

int32_t sig_sys_sigprocmask(uint64_t how, uint64_t set, uint64_t oldset_ptr,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -ESRCH;
    if (how > SIG_SETMASK) return -EINVAL;

    if (oldset_ptr) {
        uint32_t old = proc->signal_mask;
        if (copy_to_user((void *)(uintptr_t)oldset_ptr, &old, sizeof(old)) != 0)
            return -EFAULT;
    }

    switch (how) {
    case SIG_BLOCK:   proc->signal_mask |=  (uint32_t)set; break;
    case SIG_UNBLOCK: proc->signal_mask &= ~(uint32_t)set; break;
    default:          proc->signal_mask  =  (uint32_t)set; break;
    }
    proc->signal_mask &= ~sig_unblockable();
    return 0;
}

int sys_sigreturn(registers_t *saved_regs) {
    process_t *proc = process_get_current();
    if (!proc) return -ESRCH;

    uintptr_t sp = (uintptr_t)saved_regs;
    if (sp < SIG_USER_MIN || sp >= SIG_USER_MAX) return -EFAULT;
    if (sp + sizeof(registers_t) >= SIG_USER_MAX) return -EFAULT;

    /* The frame lives in the process's own address space. */
    registers_t kframe;
    uint64_t saved_mask = 0;
    page_directory_t *old_dir = paging_get_active();
    if (proc->page_dir) paging_switch_directory(proc->page_dir);
    bool ok = copy_from_user(&kframe, (const void *)sp, sizeof(kframe)) == 0;
    if (ok) ok = copy_from_user(&saved_mask,
                                (const void *)(sp + (SIGFRAME_MASK_OFF - SIGFRAME_REGS_OFF)),
                                sizeof(saved_mask)) == 0;
    if (proc->page_dir) paging_switch_directory(old_dir);
    if (!ok) return -EFAULT;

    proc->signal_mask = (uint32_t)saved_mask & ~sig_unblockable();

    registers_t *cur = g_current_regs;
    if (!cur) return -EFAULT;

    /* rax is deliberately left alone: syscall_dispatch() overwrites the frame's
     * rax with the syscall return value after this returns. */
    cur->r15 = kframe.r15; cur->r14 = kframe.r14;
    cur->r13 = kframe.r13; cur->r12 = kframe.r12;
    cur->r11 = kframe.r11; cur->r10 = kframe.r10;
    cur->r9  = kframe.r9;  cur->r8  = kframe.r8;
    cur->rbp = kframe.rbp;
    cur->rdi = kframe.rdi; cur->rsi = kframe.rsi;
    cur->rdx = kframe.rdx; cur->rcx = kframe.rcx;
    cur->rbx = kframe.rbx;
    cur->rip = kframe.rip;
    cur->rsp = kframe.rsp;
    /* The frame came from user memory: force user privilege and keep the ring
     * sane no matter what the handler's frame claims. */
    cur->rflags = (kframe.rflags | 0x200ULL) & ~0x3000ULL;
    cur->cs = (kframe.cs & ~3ULL) | 3ULL;
    cur->ss = (kframe.ss & ~3ULL) | 3ULL;
    return 0;
}

int32_t sig_sys_sigsuspend(uint64_t mask, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -SIG_EINTR;
    if (!proc->is_user) return -SIG_EINTR;

    uint32_t new_mask = (uint32_t)mask & ~sig_unblockable();
    uint32_t old_mask = proc->signal_mask;

    proc->signal_mask = new_mask;

    /* Block until a signal that is not blocked arrives. Spurious wakeups just
     * re-test the pending set. */
    uint64_t flags = read_eflags();
    cli();
    while (!(proc->pending_signals & ~proc->signal_mask)) {
        proc->state = PROC_BLOCKED;
        scheduler_schedule();
    }
    if (flags & 0x200) sti();

    proc->signal_mask = old_mask;
    return -SIG_EINTR;
}

int32_t sig_sys_sigtimedwait(uint64_t set, uint64_t info, uint64_t timeout,
                             uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)info; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -ESRCH;

    uint32_t wait_set = (uint32_t)set;
    if (!wait_set) return -EINVAL;

    /* The timeout is in milliseconds; it bounds the poll loop and nothing
     * else — no timer of its own is involved. */
    uint32_t budget_ms = (uint32_t)timeout;
    if (budget_ms > 30000) budget_ms = 30000;

    for (uint32_t waited = 0; waited <= budget_ms; waited++) {
        uint64_t flags = read_eflags();
        cli();
        uint32_t hit = proc->pending_signals & wait_set & ~proc->signal_mask;
        if (hit) {
            int signum = sig_lowest(hit);
            proc->pending_signals &= ~(1u << signum);
            if (flags & 0x200) sti();
            return signum;
        }
        if (flags & 0x200) sti();

        if (budget_ms == 0) return -EAGAIN;
        process_sleep(1);
    }
    return -EAGAIN;
}

/* ------------------------------------------------------------------ *
 * syscalls: job control (D4)
 * ------------------------------------------------------------------ */

int32_t sig_sys_setpgid(uint64_t pid, uint64_t pgid,
                        uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *me = process_get_current();
    if (!me) return -ESRCH;

    process_t *target = (pid == 0) ? me : process_get_by_pid((pid_t)pid);
    if (!target) return -ESRCH;
    if (target->pid == 0) return -EPERM;

    /* A session leader always leads its own group. */
    if (target->session == target->pid) return -EPERM;

    pid_t group = (pgid == 0) ? target->pid : (pid_t)pgid;
    process_t *leader = process_get_by_pid(group);
    if (!leader) return -ESRCH;
    if (leader->session != target->session) return -EPERM;

    target->pgrp = group;
    return 0;
}

int32_t sig_sys_getpgrp(uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *me = process_get_current();
    if (!me) return -ESRCH;
    return me->pgrp;
}

int32_t sig_sys_setsid(uint64_t a1, uint64_t a2, uint64_t a3,
                       uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *me = process_get_current();
    if (!me) return -ESRCH;
    if (me->pid == 0) return -EPERM;

    /* Already a group leader: cannot start a new session. */
    if (me->pgrp == me->pid) return -EPERM;

    me->session = me->pid;
    me->pgrp = me->pid;
    me->tty_pgrp = me->pid;
    return me->pid;
}

int32_t sig_sys_getsid(uint64_t pid, uint64_t a2, uint64_t a3,
                       uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *me = process_get_current();
    if (!me) return -ESRCH;

    process_t *target = (pid == 0) ? me : process_get_by_pid((pid_t)pid);
    if (!target) return -ESRCH;
    return target->session;
}

int32_t sig_sys_killpg(uint64_t pgrp, uint64_t signum,
                       uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sig_killpg_common((pid_t)pgrp, (int)signum);
}