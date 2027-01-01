#ifndef SIGNAL_H
#define SIGNAL_H

#include "../include/types.h"
#include "../include/system.h"
/* Forward declaration to break circular dependency */
struct process;
typedef struct process process_t;

/* ---- waitpid(2) status encoding (built by process.c, decoded by userland) ---
 * A reaped (exited) child reports its exit status in the low byte. A stopped
 * child reports 0x7f in the low byte with the stopping signal in bits 8..15.
 * A child that resumed reports 0xffff for one report. */
#define WNOHANG             1
#define WUNTRACED           2
#define WCONTINUED          8

#define WIFEXITED(s)    (((s) & 0x7f) == 0)
#define WEXITSTATUS(s)  (((s) >> 8) & 0xff)
#define WIFSTOPPED(s)   (((s) & 0xff) == 0x7f)
#define WSTOPSIG(s)     (((s) >> 8) & 0xff)
#define WIFCONTINUED(s) ((s) == 0xffff)

/* Status word written into a stopped child's exit slot so waitpid() can report
 * the job-control transition; cleared once the parent has been told. */
#define WSTOPPED_STATUS(sig)  (0x7f | (((uint32_t)(sig)) << 8))
#define WCONTINUED_STATUS     ((uint32_t)0xffff)

/* ---- delivery (D5) ---- */

/* Queue `signum` for `pid`: the pending bit is set and a blocked or sleeping
 * target is made runnable again so it reaches a return-to-user point and takes
 * its handler or default disposition. SIGKILL and SIGSEGV terminate the target
 * immediately (they can never be caught); SIGSTOP/SIGTSTP/SIGTTIN/SIGTTOU stop
 * it and SIGCONT resumes it, all on the target's state right away, because a
 * stopped process never returns to user mode to notice a queued bit. */
int  signal_send(pid_t pid, int signum);

/* Delivery point: rewrites a ring-3 register frame so the process enters
 * `signum`'s handler (or takes its default disposition) on return to user
 * mode. Safe to call with a NULL/stale frame — those are rejected. Kernel
 * threads (is_user == 0) are never delivered to. */
void signal_deliver(process_t *proc, registers_t *regs);
void signal_deliver_on_exit(process_t *proc, registers_t *regs);

/* Syscall-boundary wrappers. `signals_maybe_deliver()` is the one the
 * integrator calls at the end of syscall_dispatch(); `signal_check_current()`
 * does the same for callers without a frame (it uses g_current_regs). */
void signals_maybe_deliver(registers_t *regs);
void signal_check_current(void);

void signal_init(void);

/* What sys_kill (12), sys_killpg (159) and process_kill() should call. `pid`
 * follows kill(2) group semantics: >0 one process, 0 the caller's process
 * group, -1 every process, < -1 that process group. */
int  sig_kill_common(pid_t pid, int signum);
int  sig_killpg_common(pid_t pgrp, int signum);

/* Hard-kill helper exported by process.c: terminate `pid` now and record the
 * exit status 128+signum. The signal layer asks for a default-terminate kill
 * through this instead of recursing back through process_kill(). */
int  process_kill_signal(pid_t pid, int signum);

/* waitpid(2) with job-control options (process.c); process_wait() keeps its
 * historical two-argument signature and calls this with options = 0. */
int  process_wait_options(pid_t pid, int *status, int options);

/* ---- user-stack signal frame (shared by signal_deliver() and sigreturn) ---
 * A handler is entered with rsp pointing at this frame, so the value the
 * sigreturn trampoline passes (rdi = rsp + 8) is the saved registers_t, and the
 * mask the handler must restore sits just past it. */
#define SIGFRAME_REGS_OFF   8
#define SIGFRAME_MASK_OFF   184
#define SIGFRAME_TOTAL      192

/* ---- syscall table entries (numbers in syscall.h) ---- */
int32_t sig_sys_sigaction(uint64_t signum, uint64_t handler, uint64_t mask, uint64_t flags,
                          uint64_t a5, uint64_t a6);
int32_t sig_sys_sigprocmask(uint64_t how, uint64_t set, uint64_t oldset_ptr,
                            uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_sigsuspend(uint64_t mask, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_sigtimedwait(uint64_t set, uint64_t info, uint64_t timeout,
                             uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_setpgid(uint64_t pid, uint64_t pgid,
                        uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_getpgrp(uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_setsid(uint64_t a1, uint64_t a2, uint64_t a3,
                       uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_getsid(uint64_t pid, uint64_t a2, uint64_t a3,
                       uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_killpg(uint64_t pgrp, uint64_t signum,
                       uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sig_sys_waitpid(uint64_t pid, uint64_t status_ptr, uint64_t options,
                        uint64_t a4, uint64_t a5, uint64_t a6);

/* Existing syscall.c entries: kernel-pointer API, called by the wrappers
 * syscall.c already has for SYS_SIGACTION / SYS_SIGPROCMASK / SYS_SIGRETURN. */
int  sys_sigaction(int signum, const struct sigaction *act, struct sigaction *oldact);
int  sys_sigprocmask(int how, const uint32_t *set, uint32_t *oldset);
int  sys_sigreturn(registers_t *saved_regs);

#endif