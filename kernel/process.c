#include "process.h"
#include "scheduler.h"
#include "paging.h"
#include "pmm.h"
#include "heap.h"
#include "slab.h"
#include "timer.h"
#include "elf.h"
#include "tss.h"
#include "syscall.h"
#include "smp.h"
#include "mmap.h"
#include "shm.h"
#include "pagefault.h"
#include "apic.h"
#include "signal.h"
#include "security.h"
#include "rlimit.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../fs/vfs.h"

#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"

extern void syscall_set_kernel_stack(uintptr_t stack_top);

process_t process_table[MAX_PROCESSES];
/* current_process is per-CPU: every core schedules independently, so a
 * single global pointer lets one CPU's syscall observe another CPU's
 * running process. Indexed by local APIC id (MAX_CPUS bounds it). */
static process_t *current_process[MAX_CPUS];
static pid_t next_pid = 1;

static int current_cpu_slot(void) {
    uint32_t id = apic_get_id();
    if (id >= MAX_CPUS) id = 0;
    return (int)id;
}

/* Forward declarations */
extern void context_switch(cpu_context_t *old, cpu_context_t *new);
extern void usermode_enter_trampoline(void);
extern void fork_child_iret(void);
extern void kernel_task_trampoline(void);
static void address_space_free_dir(page_directory_t *dir);

void process_wake_waiters(process_t *child);
static int process_oom_kill_victim(void);

void process_init(void) {
    memset(process_table, 0, sizeof(process_table));
    next_pid = 1;

    /* Create process 0 (idle/kernel process) */
    process_t *idle = &process_table[0];
    idle->pid = 0;
    idle->ppid = 0;
    strcpy(idle->name, "idle");
    idle->state = PROC_RUNNING;
    idle->page_dir = paging_get_directory();
    idle->priority = 255;    /* Lowest priority */
    idle->time_slice = 1;
    idle->sandbox_caps = 0xFFFFFFFFU;

    current_process[current_cpu_slot()] = idle;

    /* OOM strategy hooks (C1): the PMM asks us to reclaim caches and pick a
     * victim when an allocation fails. */
    pmm_set_reclaim_hook(slab_reclaim_empty);
    pmm_set_oom_hook(process_oom_kill_victim);
    extern uint32_t swap_out_batch(uint32_t want);
    pmm_set_swap_hook(swap_out_batch);

    kprintf("[PROC] Process subsystem initialized (PID 0 = idle)\n");
}

/* OOM victim selection (C1): the lowest-priority live user process, ties
 * broken by the newest PID. The faulting process itself is eligible: it is
 * the one driving the allocation pressure. Returns 1 when one was killed. */
process_t *process_table_get(int index) {
    if (index < 0 || index >= MAX_PROCESSES) return NULL;
    return &process_table[index];
}

int process_table_capacity(void) { return MAX_PROCESSES; }

static int process_oom_kill_victim(void) {
    process_t *victim = NULL;
    for (int i = 1; i < MAX_PROCESSES; i++) {
        process_t *p = &process_table[i];
        if (!p->is_user) continue;
        if (p->state == PROC_UNUSED || p->state == PROC_DEAD ||
            p->state == PROC_ZOMBIE) continue;
        if (p->pid == 1) continue; /* keep PID 1 (myinit) alive so system stays usable */
        /* The caller is a valid victim too: the allocation is failing inside
         * its own page fault, so it is the process driving the pressure. */
        if (!victim || p->priority >= victim->priority) victim = p;
    }
    if (!victim) {
        kprintf("[OOM] no victim process available\n");
        return 0;
    }
    kprintf("[OOM] killing pid=%d '%s' (priority=%u) to satisfy allocation\n",
            victim->pid, victim->name, victim->priority);
    process_kill(victim->pid, 9);
    return 1;
}

static process_t *alloc_process(void) {
    for (int i = 1; i < MAX_PROCESSES; i++) {
        if (process_table[i].state == PROC_UNUSED) {
            memset(&process_table[i], 0, sizeof(process_t));
            /* D9: every slot starts life with the default limits; process_fork
             * overrides them with rlimit_inherit(). */
            rlimit_defaults(&process_table[i]);
            return &process_table[i];
        }
    }
    return NULL;
}

/* ---- kernel stack guard -------------------------------------------------- *
 * Kernel stacks are 16 contiguous PMM pages growing down from the top. An
 * overflow used to land in whatever PMM page sat below the stack — often a
 * neighbour kernel stack's live return slots — and surfaced later as #UD
 * with RIP pointing into stack bytes. Give every stack a guard page below
 * it, filled with a magic pattern; the scheduler checks it on context
 * switch so an overflow is blamed on the process that made it instead of
 * silently corrupting a peer. */
#define KERNEL_STACK_PAGES (KERNEL_STACK_SIZE / PAGE_SIZE)
#define STACK_GUARD_WORD   0xA5A5A5A5A5A5A5A5UL

static bool stack_alloc_with_guard(process_t *proc) {
    uint64_t base = pmm_alloc_contiguous(KERNEL_STACK_PAGES + 1);
    if (!base) return false;
    uint64_t *guard = (uint64_t *)(uintptr_t)base;
    for (int i = 0; i < PAGE_SIZE / 8; i++) guard[i] = STACK_GUARD_WORD;
    memset((void *)(uintptr_t)(base + PAGE_SIZE), 0, KERNEL_STACK_SIZE);
    proc->kernel_stack_base = base + PAGE_SIZE;
    proc->kernel_stack = proc->kernel_stack_base + KERNEL_STACK_SIZE;
    proc->kernel_stack -= 8;      /* ABI alignment: RSP % 16 == 8 at entry */
    proc->stack_guard_reported = false;
    kprintf("[PROC] pid %u (%s) kstack floor=0x%lx\n",
            proc->pid, proc->name, (unsigned long)proc->kernel_stack_base);
    return true;
}

void process_stack_guard_check(process_t *p) {
    if (!p || !p->kernel_stack_base || p->stack_guard_reported) return;
    uint64_t *guard = (uint64_t *)(uintptr_t)(p->kernel_stack_base - PAGE_SIZE);
    for (int i = 0; i < PAGE_SIZE / 8; i++) {
        if (guard[i] == STACK_GUARD_WORD) continue;
        /* Scanning from the deep end up: word i is the deepest stomp, so
         * the run went at least (words-after-i) * 8 bytes past the stack. */
        p->stack_guard_reported = true;
        kprintf("[STACK] pid %u (%s) wrote below its kernel stack: guard "
                "word %d/%d now 0x%lx (overflow >= %lu bytes)\n",
                p->pid, p->name, i, PAGE_SIZE / 8,
                (unsigned long)guard[i], (unsigned long)((PAGE_SIZE / 8 - i) * 8));
        return;
    }
}

/* Initialize a 512-byte FXSAVE area with valid default x87/SSE control words
 * (FCW=0x037F, MXCSR=0x1F80) so SSE/x87 code in new tasks never starts with
 * unmasked exceptions. */
static void fpu_init_state(uint8_t *fpu) {
    memset(fpu, 0, 512);
    *(uint16_t *)(fpu + 0) = 0x037F;
    *(uint32_t *)(fpu + 24) = 0x1F80;
}

process_t *process_create_kernel(const char *name, void (*entry)(void)) {
    process_t *proc = alloc_process();
    if (!proc) {
        kprintf("[PROC] Error: No free process slots!\n");
        return NULL;
    }

    proc->pid = next_pid++;
    proc->ppid = process_get_current() ? process_get_current()->pid : 0;
    strncpy(proc->name, name, PROCESS_NAME_LEN - 1);
    proc->state = PROC_CREATED;
    proc->priority = 10;
    proc->time_slice = 10;
    /* D4: a brand-new process leads its own process group and session. */
    proc->pgrp = proc->pid;
    proc->session = proc->pid;
    proc->tty_pgrp = proc->pid;
    {
        process_t *parent = process_get_current();
        if (parent) {
            proc->uid = parent->uid;
            proc->gid = parent->gid;
            proc->euid = parent->euid;
            proc->egid = parent->egid;
            proc->suid = parent->suid;
            proc->sgid = parent->sgid;
            proc->sandbox_caps = parent->sandbox_caps;
            proc->sandbox_locked = parent->sandbox_locked;
        } else {
            proc->sandbox_caps = 0xFFFFFFFFU;
        }
    }

    /* Allocate the 64KB kernel stack plus the guard page below it. */
    if (!stack_alloc_with_guard(proc)) {
        kprintf("[PROC] Failed to allocate kernel stack base page\n");
        proc->state = PROC_UNUSED;   /* release the PID slot */
        return NULL;
    }

    /* Set up initial context for first switch */
    proc->context.rsp = proc->kernel_stack;
    proc->context.rbp = proc->kernel_stack;
    proc->context.r12 = (uint64_t)entry;
    proc->context.rip = (uint64_t)kernel_task_trampoline;
    proc->context.rflags = 0x202;
    fpu_init_state(proc->context.fpu);

    /* Use kernel page directory */
    proc->page_dir = paging_get_directory();

    /* Initialize file descriptors */
    for (int i = 0; i < MAX_OPEN_FILES; i++)
        proc->fd_table[i].in_use = 0;

    /* Open stdin/stdout/stderr (FDs 0, 1, 2) */
    vfs_node_t *console = vfs_resolve_path("/dev/console");
    if (console) {
        for (int i = 0; i < 3; i++) {
            proc->fd_table[i].in_use = 1;
            proc->fd_table[i].node = console;
            proc->fd_table[i].offset = 0;
            proc->fd_table[i].flags = 0;
        }
    }

    proc->state = PROC_READY;
    scheduler_add(proc);

    kprintf("[PROC] Created kernel process '%s' (PID %d)\n", name, proc->pid);
    return proc;
}

static process_t *process_create_user_inner(const char *name, const uint8_t *elf_data,
                                            uint64_t elf_size,
                                            int argc, const char **argv, const char **envp) {
    process_t *proc = alloc_process();
    if (!proc) return NULL;

    proc->pid = next_pid++;
    proc->ppid = process_get_current() ? process_get_current()->pid : 0;
    strncpy(proc->name, name, PROCESS_NAME_LEN - 1);
    proc->state = PROC_CREATED;
    proc->priority = 20;
    proc->time_slice = 20;
    /* D4: a brand-new user process leads its own process group and session. */
    proc->pgrp = proc->pid;
    proc->session = proc->pid;
    proc->tty_pgrp = proc->pid;
    {
        process_t *parent = process_get_current();
        if (parent) {
            proc->uid = parent->uid;
            proc->gid = parent->gid;
            proc->euid = parent->euid;
            proc->egid = parent->egid;
            proc->suid = parent->suid;
            proc->sgid = parent->sgid;
            proc->sandbox_caps = parent->sandbox_caps;
            proc->sandbox_locked = parent->sandbox_locked;
        } else {
            proc->sandbox_caps = 0xFFFFFFFFU;
        }
    }

    proc->page_dir = paging_clone_directory(paging_get_directory());
    if (!proc->page_dir) {
        proc->state = PROC_UNUSED;   /* release the PID slot */
        return NULL;
    }
    proc->mm = address_space_create(proc->page_dir);
    if (!proc->mm) {
        kprintf("[PROC] Failed to allocate address-space record\n");
        address_space_free_dir(proc->page_dir);
        proc->page_dir = NULL;
        proc->state = PROC_UNUSED;
        return NULL;
    }

    /* Allocate the 64KB kernel stack plus the guard page below it. */
    if (!stack_alloc_with_guard(proc)) {
        process_destroy(proc);       /* frees stack + cloned page dir */
        return NULL;
    }
    proc->context.rsp = proc->kernel_stack;
    proc->context.rbp = proc->kernel_stack;
    proc->context.rip = (uint64_t)usermode_enter_trampoline;
    proc->context.rflags = 0x202;
    fpu_init_state(proc->context.fpu);

    uint64_t user_stack_bottom = USER_STACK_TOP - USER_STACK_SIZE;
    /* Phase 2.4 guard page: the page just below the stack is deliberately left
     * unmapped so a stack overflow faults instead of scribbling over the
     * adjacent ELF mapping. Stack frames are NX (data, never execute). */
    page_directory_t *old_dir = paging_get_active();
    paging_switch_directory(proc->page_dir);
    for (uint64_t addr = user_stack_bottom + PAGE_SIZE; addr < USER_STACK_TOP; addr += PAGE_SIZE) {
        uint64_t phys = pmm_alloc_page();
        if (!phys) {
            kprintf("[PROC] Failed to allocate user stack page\n");
            paging_switch_directory(old_dir);
            process_destroy(proc);
            return NULL;
        }
        paging_map(addr, phys, PAGE_PRESENT | PAGE_WRITE | PAGE_USER | PAGE_NX);
    }

    /* Signal-return trampoline: a tiny user-mode stub at a fixed VA that
     * every user process gets. Signal delivery points regs->rip at the
     * handler and plants this address as the handler's return target, so
     * `ret` lands here with rsp == saved_regs; the stub then invokes
     * SYS_SIGRETURN with rdi = rsp. Bytes:
     *   mov rdi, rsp        48 89 e7
     *   mov eax, 101        b8 65 00 00 00
     *   syscall             0f 05            */
    {
        uint64_t phys = pmm_alloc_page();
        if (!phys) {
            kprintf("[PROC] Failed to allocate sigtramp page\n");
            paging_switch_directory(old_dir);
            process_destroy(proc);
            return NULL;
        }
        uint8_t *stub = (uint8_t *)(uintptr_t)phys;
        stub[0]=0x48; stub[1]=0x89; stub[2]=0xE7;
        stub[3]=0xB8; stub[4]=0x65; stub[5]=0x00; stub[6]=0x00; stub[7]=0x00;
        stub[8]=0x0F; stub[9]=0x05;
        for (int i = 10; i < 4096; i++) stub[i] = 0x90;   /* nop sled */
        paging_map(USER_SIGTRAMP_VA, phys,
                   PAGE_PRESENT | PAGE_USER);   /* executable: no NX */
    }
    paging_switch_directory(old_dir);

    {
        extern int av_scan_elf(const uint8_t *data, size_t len, const char *name);
        if (av_scan_elf(elf_data, (size_t)elf_size, name) != 0) {
            kprintf("[AV] Blocked unsafe/malware ELF '%s'\n", name);
            process_destroy(proc);
            return NULL;
        }
    }
    uint64_t entry_point = elf_load(proc->page_dir, elf_data, elf_size);
    if (entry_point == 0) {
        kprintf("[PROC] Failed to load ELF for '%s'\n", name);
        process_destroy(proc);
        return NULL;
    }

    /* First ring-3 entry is delivered by usermode_enter_trampoline:
     * rdi = user entry point, rsi = user RSP.  After that the process is
     * saved/resumed through ordinary interrupt frames. */
    proc->is_user = 1;
    proc->context.rdi = entry_point;

    /* Set up initial user stack with argc, argv, envp */
    uint64_t user_rsp = USER_STACK_TOP;
    page_directory_t *old_dir2 = paging_get_active();
    paging_switch_directory(proc->page_dir);

    /* Count envp entries */
    int envc = 0;
    if (envp) {
        while (envp[envc]) envc++;
    }

    /* Calculate space needed:
     * argc (8 bytes)
     * argv[0..argc] pointers (8 * (argc + 1) bytes, including NULL terminator)
     * envp[0..envc] pointers (8 * (envc + 1) bytes, including NULL terminator)
     * auxv (8 * 2 bytes for AT_NULL)
     * string data for argv and envp
     */
    size_t total_strings = 0;
    if (argv) {
        for (int i = 0; i < argc; i++) {
            if (argv[i]) total_strings += strlen(argv[i]) + 1;
        }
    }
    if (envp) {
        for (int i = 0; i < envc; i++) {
            if (envp[i]) total_strings += strlen(envp[i]) + 1;
        }
    }

    /* Align stack to 16 bytes */
    size_t arg_data_size = sizeof(uint64_t) +                           /* argc */
                           (argc + 1) * sizeof(uint64_t) +              /* argv + NULL */
                           (envc + 1) * sizeof(uint64_t) +              /* envp + NULL */
                           2 * sizeof(uint64_t) +                       /* auxv (AT_NULL) */
                           total_strings;                               /* string data */
    arg_data_size = (arg_data_size + 15) & ~15;

    user_rsp -= arg_data_size;
    uint64_t stack_base = user_rsp;

    /* SMAP window: everything below writes the initial frame (argc/argv/envp/
     * auxv/strings) directly into the child's stack pages. */
    stac();

    /* Write argc */
    *(uint64_t *)user_rsp = argc;
    user_rsp += sizeof(uint64_t);

    /* Write argv pointers */
    uint64_t *argv_ptrs = (uint64_t *)user_rsp;
    user_rsp += (argc + 1) * sizeof(uint64_t);

    /* Write envp pointers */
    uint64_t *envp_ptrs = (uint64_t *)user_rsp;
    user_rsp += (envc + 1) * sizeof(uint64_t);

    /* Write auxv (just AT_NULL) */
    uint64_t *auxv = (uint64_t *)user_rsp;
    auxv[0] = 0;  /* AT_NULL type */
    auxv[1] = 0;  /* AT_NULL value */
    user_rsp += 2 * sizeof(uint64_t);

    /* Copy string data */
    char *str_dest = (char *)user_rsp;

    if (argv) {
        for (int i = 0; i < argc; i++) {
            argv_ptrs[i] = (uint64_t)(uintptr_t)str_dest;
            if (argv[i]) {
                size_t len = strlen(argv[i]) + 1;
                memcpy(str_dest, argv[i], len);
                str_dest += len;
            } else {
                argv_ptrs[i] = 0;
            }
        }
        argv_ptrs[argc] = 0;  /* NULL terminator */
    } else {
        argv_ptrs[0] = 0;
    }

    if (envp) {
        for (int i = 0; i < envc; i++) {
            envp_ptrs[i] = (uint64_t)(uintptr_t)str_dest;
            if (envp[i]) {
                size_t len = strlen(envp[i]) + 1;
                memcpy(str_dest, envp[i], len);
                str_dest += len;
            } else {
                envp_ptrs[i] = 0;
            }
        }
        envp_ptrs[envc] = 0;  /* NULL terminator */
    } else {
        envp_ptrs[0] = 0;
    }

    clac();

    paging_switch_directory(old_dir2);

    proc->context.rsi = stack_base;

    /* D11: set per-process FS base for user TLS.
     * userland crt0 initializes the TCB (with stack-protector canary at
     * fs:0x28) and calls SYS_SET_TLS before entering main(). */
    proc->tls_base = USER_STACK_TOP;

    for (int i = 0; i < MAX_OPEN_FILES; i++)
        proc->fd_table[i].in_use = 0;

    vfs_node_t *console = vfs_resolve_path("/dev/console");
    if (console) {
        for (int i = 0; i < 3; i++) {
            proc->fd_table[i].in_use = 1;
            proc->fd_table[i].node = console;
            proc->fd_table[i].offset = 0;
        }
    }

    proc->state = PROC_READY;
    scheduler_add(proc);

    kprintf("[PROC] Created user process '%s' (PID %d, entry=0x%016llX)\n",
            name, proc->pid, (unsigned long long)entry_point);
    return proc;
}

/* Process creation switches the active page directory to the new address space
 * while mapping the stack and ELF. A timer tick landing in that window would
 * scheduler_schedule() into another process, which would then run under the
 * half-built directory and fault at its own user addresses. Creation is short,
 * so hold interrupts across the whole build. */
process_t *process_create_user(const char *name, const uint8_t *elf_data, uint64_t elf_size) {
    return process_create_user_with_args(name, elf_data, elf_size, 0, NULL, NULL);
}

process_t *process_create_user_with_args(const char *name, const uint8_t *elf_data, uint64_t elf_size,
                                         int argc, const char **argv, const char **envp) {
    uint64_t flags = read_eflags();
    cli();
    process_t *proc = process_create_user_inner(name, elf_data, elf_size, argc, argv, envp);
    if (flags & 0x200) sti();
    return proc;
}

/* Tear down one user page directory and every frame reachable through it.
 * Only the last reference to an address_space calls this. */
static void address_space_free_dir(page_directory_t *dir) {
    if (!dir || dir == paging_get_directory()) return;
    page_directory_t *old_dir = paging_get_active();
    paging_switch_directory(dir);
    /* Free every frame owned by this address space: the ELF image VMA, the
     * user stack, mmap regions and the signal trampoline. Kernel identity-
     * mapped pages are shared and must NOT be released here. */
    for (uint64_t addr = ELF_USER_VMA_MIN; addr < USER_STACK_TOP; addr += PAGE_SIZE) {
        uint64_t phys = paging_get_physical(addr);
        if (phys) {
            /* shm_owns_phys(): shared segment frames may be mapped into
             * other live processes; freeing them here corrupts them. */
            if (!shm_owns_phys(phys)) pmm_free_page(phys);
            paging_unmap(addr);
        }
    }
    /* The address space is finished with: leave it for good before its
     * page tables are released. The caller's context must never resume
     * under it, so if that is where we came from, fall back to the
     * kernel directory. */
    if (old_dir == dir)
        old_dir = paging_get_directory();
    paging_switch_directory(paging_get_directory());
    paging_free_directory(dir);
    paging_switch_directory(old_dir);
}

address_space_t *address_space_create(page_directory_t *dir) {
    address_space_t *mm = (address_space_t *)kmalloc(sizeof(*mm));
    if (!mm) return NULL;
    mm->page_dir = dir;
    mm->refs = 1;
    return mm;
}

void address_space_retain(address_space_t *mm) {
    if (!mm) return;
    __sync_add_and_fetch(&mm->refs, 1);
}

void address_space_release(address_space_t *mm) {
    if (!mm) return;
    if (__sync_sub_and_fetch(&mm->refs, 1) != 0) return;
    address_space_free_dir(mm->page_dir);
    kfree(mm);
}

void process_destroy(process_t *proc) {
    if (!proc || proc->pid == 0) return;

    cli();
    proc->state = PROC_DEAD;
    scheduler_remove(proc);

    if (proc->kernel_stack_base) {
        /* The PMM run is guard page + 16 stack pages; kernel_stack_base
         * points at the second page, so free from one page below it. */
        for (int i = 0; i < KERNEL_STACK_PAGES + 1; i++) {
            uint64_t page = proc->kernel_stack_base - PAGE_SIZE + i * PAGE_SIZE;
            if (page) pmm_free_page(page);
        }
    }
    if (proc->mm) {
        /* Thread-group members share the space: only the last release frees
         * the directory and the user frames. */
        address_space_release(proc->mm);
        proc->mm = NULL;
        proc->page_dir = NULL;
    } else if (proc->page_dir && proc->page_dir != paging_get_directory()) {
        address_space_free_dir(proc->page_dir);
        proc->page_dir = NULL;
    }
    /* Release this address space's bookkeeping: VMAs and mmap regions are
     * global lists and must not be inherited by the next process. */
    vma_cleanup_process(proc);
    mmap_cleanup_process(proc);
    proc->state = PROC_UNUSED;
    sti();
}

void process_exit(int code) {
    process_t *proc = process_get_current();
    if (!proc || proc->pid == 0) {
        PANIC("Idle process tried to exit!");
        return;
    }

    kprintf("[PROC] Process '%s' (PID %d) exited with code %d\n",
            proc->name, proc->pid, code);

    cli();
    proc->exit_code = code;
    proc->state = PROC_ZOMBIE;
    scheduler_remove(proc);

    /* Reparent children to init (PID 1) */
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state != PROC_UNUSED &&
            process_table[i].ppid == proc->pid) {
            process_table[i].ppid = 1;
        }
    }

    process_wake_waiters(proc);

    scheduler_schedule();
    /* Should not return */
    hang();
}

void process_yield(void) {
    uint64_t eflags = read_eflags();
    cli();
    process_t *cur = process_get_current();
    if (cur)
        cur->state = PROC_READY;
    scheduler_schedule();
    if (eflags & 0x200) sti();
}

void process_sleep(uint32_t ms) {
    process_t *cur = process_get_current();
    if (!cur || cur->pid == 0) {
        /* Kernel idle: just busy-wait with HLT */
        uint64_t target = timer_get_ticks() + ms;
        while (timer_get_ticks() < target)
            hlt();
        return;
    }

    uint64_t eflags = read_eflags();
    cli();
    cur->state = PROC_SLEEPING;
    cur->sleep_until = timer_get_ticks() + ms;
    scheduler_schedule();
    if (eflags & 0x200) sti();
}

void process_block(process_t *proc) {
    uint64_t eflags = read_eflags();
    cli();
    proc->state = PROC_BLOCKED;
    if (proc == process_get_current())
        scheduler_schedule();
    if (eflags & 0x200) sti();
}

void process_unblock(process_t *proc) {
    /* Preserve the caller's interrupt state: callers inside a cli()'d
     * critical section (e.g. process_exit) must not have IRQs re-enabled
     * mid-section by an unconditional sti(). */
    uint64_t eflags = read_eflags();
    cli();
    if (proc->state == PROC_BLOCKED || proc->state == PROC_SLEEPING) {
        proc->state = PROC_READY;
        scheduler_add(proc);
        /* If the just-unblocked task has higher effective priority than the
           current task, pre-empt immediately instead of waiting for the
           next timer tick. */
        process_t *cur = process_get_current();
        if (cur && cur->pid != proc->pid) {
            runqueue_t *rq = get_runqueue();
            uint32_t cur_eff = sched_effective_priority(cur, rq);
            uint32_t new_eff = sched_effective_priority(proc, rq);
            if (new_eff < cur_eff) {
                scheduler_schedule();
            }
        }
    }
    if (eflags & 0x200) sti();
}

process_t *process_get_current(void) {
    return current_process[current_cpu_slot()];
}

void process_set_current(process_t *proc) {
    current_process[current_cpu_slot()] = proc;
}

process_t *process_get_by_pid(pid_t pid) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].pid == pid &&
            process_table[i].state != PROC_UNUSED)
            return &process_table[i];
    }
    return NULL;
}

pid_t process_fork(registers_t *frame) {
    /* Ring-3 fork: duplicate the parent's address space and resume the child
     * at the instruction following its SYSCALL (returning 0 from fork()). */
    process_t *parent = process_get_current();
    if (!parent || !parent->is_user || !frame) {
        kprintf("[PROC] fork: requires a Ring-3 parent with a syscall frame\n");
        return -1;
    }

    process_t *child = alloc_process();
    if (!child) {
        kprintf("[PROC] fork: no free process slots\n");
        return -1;
    }

    child->pid = next_pid++;
    child->ppid = parent->pid;
    strncpy(child->name, parent->name, PROCESS_NAME_LEN - 1);
    child->name[PROCESS_NAME_LEN - 1] = '\0';
    child->state = PROC_CREATED;
    child->priority = parent->priority;
    child->time_slice = parent->time_slice;
    child->is_user = 1;
    child->wait_child = 0;
    child->exit_code = 0;

    /* D4: the child joins the parent's process group and session (a new group
     * is only created by setpgid()/setsid()). */
    child->pgrp = parent->pgrp;
    child->session = parent->session;
    child->tls_base = parent->tls_base;
    child->is_thread = 0;

    /* D9: limits are inherited, as are the signal mask and dispositions. */
    rlimit_inherit(child, parent);
    child->signal_mask = parent->signal_mask;
    child->pending_signals = 0;
    for (int i = 0; i < NSIGNALS; i++)
        child->sig_actions[i] = parent->sig_actions[i];

    /* Copy-on-write fork: page tables are deep-copied but every user frame in
     * the parent band is shared reference-counted. Writable entries lose their
     * write bit in both trees and carry PAGE_COW, so the first write in either
     * process takes a COW fault and copies just that page. This replaces the
     * old eager full-copy loop, which duplicated ~64 MB of tables and frames
     * on every fork. */
    child->page_dir = paging_clone_directory_cow(parent->page_dir,
                                                  ELF_USER_VMA_MIN, USER_STACK_TOP);
    if (!child->page_dir) {
        kprintf("[PROC] fork: failed to clone page directory\n");
        child->state = PROC_UNUSED;
        return -1;
    }
    /* fork() gives the child its own address space (fresh reference). */
    child->mm = address_space_create(child->page_dir);
    if (!child->mm) {
        kprintf("[PROC] fork: failed to allocate address-space record\n");
        process_destroy(child);
        return -1;
    }

    /* Allocate the 64KB kernel stack plus the guard page below it. */
    if (!stack_alloc_with_guard(child)) {
        kprintf("[PROC] fork: failed to allocate kernel stack\n");
        process_destroy(child);   /* frees stack + cloned page dir */
        return -1;
    }

    /* Copy the file descriptor table. */
    for (int i = 0; i < MAX_OPEN_FILES; i++)
        child->fd_table[i] = parent->fd_table[i];

    /* The child owns a copy of the address space, so it needs its own VMA
     * and mmap-region bookkeeping; otherwise munmap/mprotect in the child
     * operate on (or fail against) the parent's entries. */
    vma_clone_process(parent, child);
    mmap_clone_process(parent, child);

    /* The child resumes in Ring 3 through fork_child_iret with a copied
     * registers_t frame (rax forced to 0 = "child side of fork"). */
    registers_t *cframe = (registers_t *)(child->kernel_stack - sizeof(registers_t));
    memcpy(cframe, frame, sizeof(registers_t));
    cframe->rax = 0;
    cframe->int_no = 0;
    cframe->err_code = 0;

/* Set context at the byte offsets expected by context_switch assembly:
 *   byte 64 from context start  -> RSP (kernel stack pointer)
 *   byte 72 from context start  -> RIP (fork_child_iret)
 *   byte 80 from context start  -> RFLAGS (0x202)
 * These fixed byte offsets differ from the C struct field offsets,
 * so we directly write to the context buffer using uint64_t indexing.
 */
    uint64_t *ctx = (uint64_t *)&child->context;

    /* Byte offset 64 (word index 8): RSP = cframe (kernel stack frame) */
    ctx[8] = (uint64_t)cframe;

    /* Byte offset 72 (word index 9): RIP = fork_child_iret */
    ctx[9] = (uint64_t)fork_child_iret;

    /* Byte offset 80 (word index 10): RFLAGS = 0x202 */
    ctx[10] = 0x202;

    /* Also maintain C struct field consistency for other users */
    child->context.rsp = (uint64_t)cframe;
    child->context.rip = (uint64_t)fork_child_iret;
    child->context.rflags = 0x202;
    memcpy(child->context.fpu, parent->context.fpu, sizeof(child->context.fpu));

    child->state = PROC_READY;
    scheduler_add(child);
    kprintf("[PROC] fork: '%s' (PID %d) -> child PID %d\n",
            parent->name, parent->pid, child->pid);
    return child->pid;
}

/* Wake any parents blocked in process_wait for the given child. */
void process_wake_waiters(process_t *child) {
    if (!child) return;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = &process_table[i];
        if (p->state != PROC_BLOCKED) continue;
        if (p->wait_child == child->pid || p->wait_child == (pid_t)-1)
            process_unblock(p);
    }
}

/* waitpid(2) semantics (D4/D5), shared by process_wait() and sig_sys_waitpid().
 *
 *   * a reaped (exited) child reports its exit status in the low byte;
 *   * WUNTRACED reports a stopped child as 0x7f | (signal << 8) — WIFSTOPPED —
 *     without reaping it, once per transition;
 *   * WCONTINUED reports a child that resumed as 0xffff, once per transition;
 *   * WNOHANG returns 0 instead of blocking when nothing is reportable.
 *
 * `pid` > 0 names one child, anything else means "any child" (the historical
 * behaviour of process_wait()).
 */
int process_wait_options(pid_t pid, int *status, int options) {
    process_t *parent = process_get_current();
    if (!parent || parent->pid == 0) return -1;

    for (;;) {
        bool found_live = false;
        process_t *zombie = NULL;
        process_t *report = NULL;
        int zcode = 0;
        int report_status = 0;
        pid_t zpid = 0;

        /* The scan and the block decision must be atomic w.r.t. the child's
         * exit path: if a child exits between "scan says alive" and "cli()",
         * process_wake_waiters() sees us still PROC_RUNNING, records no
         * wakeup, and we block forever. Do the whole check under cli(). */
        cli();
        for (int i = 0; i < MAX_PROCESSES; i++) {
            process_t *p = &process_table[i];
            if (p->state == PROC_UNUSED) continue;
            if (p->ppid != parent->pid) continue;
            if (pid >= 0 && p->pid != pid) continue;

            if (p->state == PROC_ZOMBIE) {
                zombie = p;
                zcode = p->exit_code;
                zpid = p->pid;
                break;
            }

            /* Job-control transitions. The exit_code slot doubles as the
             * transition marker while the child is stopped/continued; clearing
             * it on report keeps each transition from being reported twice. */
            if ((options & WUNTRACED) && p->state == PROC_STOPPED &&
                (p->exit_code & 0xff) == 0x7f) {
                report = p;
                report_status = p->exit_code;
                p->exit_code = 0;
                break;
            }
            if ((options & WCONTINUED) && p->state != PROC_STOPPED &&
                (uint32_t)p->exit_code == WCONTINUED_STATUS) {
                report = p;
                report_status = p->exit_code;
                p->exit_code = 0;
                break;
            }
            found_live = true;
        }

        if (zombie) {
            sti();
            process_destroy(zombie);
            kprintf("[PROC] wait: reaped child PID %d (code %d)\n", zpid, zcode);
            if (status) *status = zcode & 0xff;
            return zpid;
        }

        if (report) {
            sti();
            kprintf("[PROC] wait: reported child PID %d (status 0x%x)\n",
                    report->pid, report_status);
            if (status) *status = report_status;
            return report->pid;
        }

        if (!found_live) { sti(); return -ECHILD; }
        if (options & WNOHANG) { sti(); return 0; }

        /* A matching child is alive: block until it dies (or, with the job
         * control options, until it changes state — SIGCHLD wakes us through
         * process_wake_waiters()). */
        parent->wait_child = pid;
        parent->state = PROC_BLOCKED;
        scheduler_schedule();
        parent->wait_child = 0;
        sti();
    }
}

int process_wait(pid_t pid, int *status) {
    return process_wait_options(pid, status, 0);
}

/* SYS_WAITPID (160): waitpid() with the D4/D5 option bits. */
int32_t sig_sys_waitpid(uint64_t pid, uint64_t status_ptr, uint64_t options,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    int status = 0;
    int ret = process_wait_options((pid_t)pid, status_ptr ? &status : NULL,
                                   (int)options);
    if (ret > 0 && status_ptr) {
        if (copy_to_user((void *)(uintptr_t)status_ptr, &status, sizeof(status)) != 0)
            return -EFAULT;
    }
    return ret;
}

/* Rebind every process whose controlling vty is `from` onto `to`. Used when a
 * terminal window closes and its vty slot returns to the pool: without it the
 * shell would keep writing into a slot the next terminal reuses. */
void process_rebind_vtty(struct vtty *from, struct vtty *to) {
    if (!from) return;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = &process_table[i];
        if (p->state == PROC_UNUSED) continue;
        if (p->vtty == from) p->vtty = to;
    }
}

/* Terminate `pid` right now with the conventional 128+signum exit status. This
 * is the hard kill the signal layer asks for when a signal's disposition is
 * "terminate" and no user frame is available (SIGKILL/SIGSEGV, or a default
 * disposition on a process that is not at a return-to-user point). It must not
 * route back through process_kill(): that would recurse. */
int process_kill_signal(pid_t pid, int signum) {
    cli();
    process_t *proc = process_get_by_pid(pid);
    if (!proc) {
        sti();
        return -ESRCH;
    }
    if (proc->state == PROC_ZOMBIE || proc->state == PROC_UNUSED ||
        proc->state == PROC_DEAD) {
        sti();
        return -ESRCH;                 /* Already dead/being reaped */
    }
    if (proc->pid == 0) {
        sti();
        return -EPERM;                 /* never the idle task */
    }

    proc->exit_code = 128 + signum;

    if (proc == process_get_current()) {
        /* Suicide: mirror process_exit (never returns). */
        proc->state = PROC_ZOMBIE;
        for (int i = 0; i < MAX_PROCESSES; i++) {
            if (process_table[i].state != PROC_UNUSED &&
                process_table[i].ppid == proc->pid)
                process_table[i].ppid = 1;
        }
        process_wake_waiters(proc);
        scheduler_schedule();
        hang();
    }

    proc->state = PROC_ZOMBIE;
    scheduler_remove(proc);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state != PROC_UNUSED &&
            process_table[i].ppid == proc->pid)
            process_table[i].ppid = 1;
    }
    process_wake_waiters(proc);
    sti();
    kprintf("[PROC] kill: PID %d (signal %d)\n", pid, signum);
    return 0;
}

int process_kill(pid_t pid, int signal) {
    /* Delivery (D5) owns every disposition now: SIGKILL and SIGSEGV still
     * terminate the target immediately, everything else is queued and taken by
     * the target at its next return to user mode. */
    return sig_kill_common(pid, signal);
}

int process_exec(const char *path, const char **argv) {
    /* The runtime-unsafe half of exec (discarding the current address space
     * mid-frame). sys_execve keeps its spawn-a-new-process semantics, see
     * syscall.c. */
    (void)path; (void)argv;
    return -ENOSYS;
}

int process_alloc_fd(process_t *proc) {
    /* D9: RLIMIT_FILES caps open descriptors (0 = unlimited). */
    if (proc && !rlimit_fd_allowed(proc)) return -1;
    for (int i = 3; i < MAX_OPEN_FILES; i++) {
        if (!proc->fd_table[i].in_use) {
            proc->fd_table[i].in_use = 1;
            return i;
        }
    }
    return -1;
}

void process_free_fd(process_t *proc, int fd) {
    if (fd >= 0 && fd < MAX_OPEN_FILES) {
        proc->fd_table[fd].in_use = 0;
        proc->fd_table[fd].node = NULL;
    }
}

uint32_t process_count(void) {
    uint32_t count = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state != PROC_UNUSED)
            count++;
    }
    return count;
}

void process_dump_all(void) {
    kprintf("\n  PID  PPID  STATE      PRIO  NAME\n");
    kprintf("  ---  ----  ---------  ----  ----\n");

    const char *state_names[] = {
        "UNUSED", "CREATED", "READY", "RUNNING",
        "BLOCKED", "SLEEPING", "ZOMBIE", "DEAD", "STOPPED"
    };

    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = &process_table[i];
        if (p->state == PROC_UNUSED) continue;

        kprintf("  %-4d %-5d %-10s %-5d %s%s\n",
                p->pid, p->ppid,
                state_names[p->state],
                p->priority,
                p->name,
                (p == process_get_current()) ? " *" : "");
    }
    kprintf("\n");
}

/* Credential syscalls (178-186) */
uint32_t process_getuid(void) {
    process_t *proc = process_get_current();
    return proc ? proc->uid : 0;
}

int process_setuid(uint32_t uid) {
    process_t *proc = process_get_current();
    if (!proc) return -1;
    extern const char *auth_get_current_user(void);
    extern bool login_is_locked(void);
    const char *u = auth_get_current_user();
    if (!u || u[0] == '\0' || login_is_locked()) return -EPERM;
    proc->uid = uid;
    return 0;
}

uint32_t process_getgid(void) {
    process_t *proc = process_get_current();
    return proc ? proc->gid : 0;
}

int process_setgid(uint32_t gid) {
    process_t *proc = process_get_current();
    if (!proc) return -1;
    extern const char *auth_get_current_user(void);
    extern bool login_is_locked(void);
    const char *u = auth_get_current_user();
    if (!u || u[0] == '\0' || login_is_locked()) return -EPERM;
    proc->gid = gid;
    return 0;
}

uint32_t process_geteuid(void) {
    process_t *proc = process_get_current();
    return proc ? proc->euid : 0;
}

uint32_t process_getegid(void) {
    process_t *proc = process_get_current();
    return proc ? proc->egid : 0;
}

int process_elevate(const char *username, const char *password) {
    if (!username || !password) return -1;
    /* Check credentials and set effective UID to 0 (root) */
    extern int auth_validate(const char *user, const char *pass);
    if (auth_validate(username, password)) {
        process_t *proc = process_get_current();
        if (proc) {
            proc->euid = 0;
            proc->egid = 0;
        }
        return 0;
    }
    return -1;
}

int process_sandbox_entry(uint32_t caps) {
    process_t *proc = process_get_current();
    if (!proc) return -1;
    /* Limit capabilities to requested caps */
    proc->sandbox_caps = caps;
    proc->sandbox_locked = 1;
    return 0;
}

int process_perm_request(const char *app, uint32_t resource) {
    if (!app) return -1;
    /* Permission requests are logged - actual grant depends on policy */
    kprintf("[PERM] %s requests permission for resource %u\n", app, resource);
    return 0;
}

/* Working directory management */
const char *process_get_cwd(process_t *proc) {
    if (!proc) return "/";
    if (!proc->cwd[0]) return "/";
    return proc->cwd;
}

void process_set_cwd(process_t *proc, const char *path) {
    if (!proc || !path) return;
    strncpy(proc->cwd, path, sizeof(proc->cwd) - 1);
    proc->cwd[sizeof(proc->cwd) - 1] = '\0';
}

