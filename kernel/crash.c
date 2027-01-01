#include "crash.h"
#include "process.h"
#include "paging.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../drivers/rtc.h"

static crash_dump_t g_crash_dump __attribute__((section(".data")));

/* Only dump memory inside the identity-mapped low-RAM band so a wild
 * pointer in a register cannot fault the fault handler itself. */
#define CRASH_DUMP_LO 0x1000UL
#define CRASH_DUMP_HI 0xF000000UL

static bool dump_addr_ok(uintptr_t a, uintptr_t bytes) {
    return a >= CRASH_DUMP_LO && a + bytes <= CRASH_DUMP_HI && a + bytes >= a;
}

/* Eight bytes per item keeps the output compact; unaligned loads are fine
 * on x86-64 and stack data is rarely 8-byte aligned at the deep end. */
static void crash_hexdump(const char *tag, uintptr_t addr, int nbytes) {
    if (!dump_addr_ok(addr, (uintptr_t)nbytes)) {
        kprintf("[CRASH-DUMP] %s 0x%lx: (unmapped)\n", tag, (unsigned long)addr);
        return;
    }
    for (int off = 0; off < nbytes; off += 16) {
        kprintf("[CRASH-DUMP] %s 0x%lx:", tag, (unsigned long)(addr + off));
        for (int i = 0; i < 16 && off + i < nbytes; i += 8) {
            uint64_t v;
            __builtin_memcpy(&v, (const void *)(addr + off + i), 8);
            kprintf(" 0x%lx", (unsigned long)v);
        }
        kprintf("\n");
    }
}

/* Coarse map of the current task's kernel stack: one character per 64-byte
 * chunk, 64 chunks (4KB = one page) per row, printed top down. The chunk
 * shows its strongest signal: C = kernel code/data pointer, H = heap
 * pointer, S = stack pointer, ? = other nonzero, . = all zero. The shape
 * of the smear says whether a block was copied over the stack, a frame
 * was rewritten, or a pointer ran wild. */
static void crash_stack_map(uint64_t rsp) {
    (void)rsp;
    process_t *cur = process_get_current();
    if (!cur || !cur->kernel_stack_base) return;
    uint64_t floor = cur->kernel_stack_base;
    uint64_t top   = cur->kernel_stack;
    if (!dump_addr_ok(floor, top - floor)) return;
    kprintf("[CRASH-DUMP] stack map 64B/char, rows are 4KB pages, floor=0x%lx top=0x%lx\n",
            (unsigned long)floor, (unsigned long)top);
    for (uint64_t page = (top - 1) & ~(uint64_t)0xFFF; page >= floor; page -= 0x1000) {
        char row[65];
        for (int c = 63; c >= 0; c--) {
            uint64_t base = page + (uint64_t)c * 64;
            if (base < floor) { row[63 - c] = ' '; continue; }
            char cls = '.';
            for (int w = 0; w < 8 && cls != 'C'; w++) {
                uint64_t v;
                __builtin_memcpy(&v, (const void *)(base + w * 8), 8);
                char k;
                if (v == 0) k = '.';
                else if (v >= 0x100000UL && v <= 0x900000UL) k = 'C';
                else if (v >= 0x4000000UL && v < 0x5000000UL) k = 'H';
                else if (v >= floor && v <= top) k = 'S';
                else k = '?';
                if (k == 'C') { cls = 'C'; break; }
                if (cls == '.' || (cls == '?' ) || (k == 'H' && cls != 'H') ||
                    (k == 'S' && cls == '.'))
                    cls = (k == '.') ? cls : k;
            }
            row[63 - c] = cls;
        }
        row[64] = 0;
        kprintf("[CRASH-DUMP]   p0x%lx |%s|\n", (unsigned long)page, row);
        if (page < floor + 0x1000) break;
    }
}

static inline bool is_valid_stack_ptr(uintptr_t ptr) {
    if ((ptr & 0x7) != 0) return false;
    /* Must not be in the null-page / low BIOS memory (< 64KB) */
    if (ptr < 0x10000) return false;
    /* x86-64 canonical check:
     * Lower canonical half: 0x0000000000000000 .. 0x00007FFFFFFFFFFF
     * Upper canonical half: 0xFFFF800000000000 .. 0xFFFFFFFFFFFFFFFF
     * Any address in the middle is non-canonical and causes #GP (exception 13) if dereferenced! */
    if (ptr > 0x00007FFFFFFFFFFFULL && ptr < 0xFFFF800000000000ULL) return false;
    return true;
}

static uint32_t walk_stack(uint64_t rbp, uint64_t *out_frames, uint32_t max_depth) {
    uint32_t depth = 0;
    uintptr_t cur_frame = (uintptr_t)rbp;

    while (cur_frame && depth < max_depth) {
        if (!is_valid_stack_ptr(cur_frame)) break;

        uint64_t *frame = (uint64_t *)cur_frame;
        uint64_t next_frame = frame[0];
        uint64_t rip = frame[1];

        /* Only record canonical instruction pointers */
        if (is_valid_stack_ptr(rip)) {
            out_frames[depth++] = rip;
        } else {
            break;
        }

        /* Stack frames MUST advance upwards in memory (stacks grow downwards).
         * Disallow loops, backward pointers, or huge jumps (> 64 KB). */
        if (next_frame <= cur_frame || next_frame > cur_frame + 0x10000) {
            break;
        }
        cur_frame = (uintptr_t)next_frame;
    }
    return depth;
}

void crash_dump_save(const char *msg, registers_t *regs) {
    static volatile int in_crash_save = 0;
    if (in_crash_save) return;
    in_crash_save = 1;

    g_crash_dump.magic = CRASH_DUMP_MAGIC;
    g_crash_dump.version = 1;
    g_crash_dump.timestamp = 0;

    if (regs) {
        g_crash_dump.regs = *regs;
        if (is_valid_stack_ptr(regs->rbp)) {
            g_crash_dump.stack_depth = walk_stack(regs->rbp, g_crash_dump.stack_trace, 64);
        } else {
            g_crash_dump.stack_depth = 0;
        }
    } else {
        memset(&g_crash_dump.regs, 0, sizeof(registers_t));
        uint64_t cur_rbp = 0;
        __asm__ volatile("movq %%rbp, %0" : "=r"(cur_rbp));
        if (is_valid_stack_ptr(cur_rbp)) {
            g_crash_dump.stack_depth = walk_stack(cur_rbp, g_crash_dump.stack_trace, 64);
        } else {
            g_crash_dump.stack_depth = 0;
        }
    }

    if (msg) {
        strncpy(g_crash_dump.panic_msg, msg, sizeof(g_crash_dump.panic_msg) - 1);
        g_crash_dump.panic_msg[sizeof(g_crash_dump.panic_msg) - 1] = '\0';
    }

    kprintf("[CRASH-DUMP] Recorded kernel crash dump: %s\n", g_crash_dump.panic_msg);
    if (regs) {
        kprintf("[CRASH-DUMP] RIP=0x%lx RSP=0x%lx RBP=0x%lx\n",
                (unsigned long)regs->rip, (unsigned long)regs->rsp, (unsigned long)regs->rbp);
        kprintf("[CRASH-DUMP] vec=%lu err=0x%lx CS=0x%lx SS=0x%lx FL=0x%lx\n",
                (unsigned long)regs->int_no, (unsigned long)regs->err_code,
                (unsigned long)regs->cs, (unsigned long)regs->ss,
                (unsigned long)regs->rflags);
        kprintf("[CRASH-DUMP] rax=0x%lx rbx=0x%lx rcx=0x%lx rdx=0x%lx\n",
                (unsigned long)regs->rax, (unsigned long)regs->rbx,
                (unsigned long)regs->rcx, (unsigned long)regs->rdx);
        kprintf("[CRASH-DUMP] rsi=0x%lx rdi=0x%lx r8=0x%lx r9=0x%lx\n",
                (unsigned long)regs->rsi, (unsigned long)regs->rdi,
                (unsigned long)regs->r8, (unsigned long)regs->r9);
        kprintf("[CRASH-DUMP] r10=0x%lx r11=0x%lx r12=0x%lx r13=0x%lx\n",
                (unsigned long)regs->r10, (unsigned long)regs->r11,
                (unsigned long)regs->r12, (unsigned long)regs->r13);
        kprintf("[CRASH-DUMP] r14=0x%lx r15=0x%lx\n",
                (unsigned long)regs->r14, (unsigned long)regs->r15);
    }

    /* ---- stack forensics ----
     * A crash inside a time slice never reaches the scheduler's guard
     * check, so re-check this task's stack guard here. Then show what the
     * CPU was executing (stack bytes when control flow was hijacked) and
     * what sits in the deepest frames. */
    process_t *cur = process_get_current();
    uintptr_t crash_top = 0;
    if (cur) {
        crash_top = (uintptr_t)cur->kernel_stack;
        kprintf("[CRASH-DUMP] task pid=%u name=%s kstack base=0x%lx top=0x%lx\n",
                cur->pid, cur->name,
                (unsigned long)cur->kernel_stack_base, (unsigned long)cur->kernel_stack);
        if (cur->kernel_stack_base && dump_addr_ok(cur->kernel_stack_base - PAGE_SIZE, PAGE_SIZE)) {
            uint64_t *guard = (uint64_t *)(uintptr_t)(cur->kernel_stack_base - PAGE_SIZE);
            int dirty = -1;
            for (int i = 0; i < PAGE_SIZE / 8; i++) {
                if (guard[i] != 0xA5A5A5A5A5A5A5A5UL) { dirty = i; break; }
            }
            if (dirty >= 0)
                kprintf("[CRASH-DUMP] guard DIRTY: word %d = 0x%lx\n",
                        dirty, (unsigned long)guard[dirty]);
            else
                kprintf("[CRASH-DUMP] guard clean (no overflow past stack floor)\n");
        }
    }
    if (regs) {
        if (regs->rip > 16) crash_hexdump("code", (uintptr_t)regs->rip - 16, 48);
        if (is_valid_stack_ptr(regs->rsp)) {
            /* Include the slot below RSP: when a `ret` consumed the bad
             * address, the popped value sits at RSP-8. Also cover the
             * deeper (already-returned) frames: their leftovers identify
             * the call chain that was active around the corruption. */
            crash_hexdump("stk", (uintptr_t)regs->rsp - 0x340, 0x540);
            crash_hexdump("rbp", (uintptr_t)regs->rbp - 0x40, 0x80);
            crash_stack_map(regs->rsp);
            /* Top-of-stack hexdump: the stray-execution runway observed in
             * the -d int logs lives in the upper stack region; dumping it
             * lets the postmortem disassemble the bytes the CPU executed. */
            if (crash_top > 0x2400 && dump_addr_ok(crash_top - 0x2400, 0x2400))
                crash_hexdump("wtop", crash_top - 0x2400, 0x2400);
        }
        if (g_crash_dump.stack_depth > 0) {
            kprintf("[CRASH-DUMP] frames (%u):", g_crash_dump.stack_depth);
            for (uint32_t i = 0; i < g_crash_dump.stack_depth && i < 12; i++)
                kprintf(" 0x%lx", (unsigned long)g_crash_dump.stack_trace[i]);
            kprintf("\n");
        }
    }
}

void crash_dump_check(void) {
    if (g_crash_dump.magic == CRASH_DUMP_MAGIC) {
        kprintf("[CRASH-RECOVERY] Previous boot panic detected: %s\n", g_crash_dump.panic_msg);
        kprintf("[CRASH-RECOVERY] RIP=0x%lx RSP=0x%lx\n",
                (unsigned long)g_crash_dump.regs.rip, (unsigned long)g_crash_dump.regs.rsp);
        g_crash_dump.magic = 0;
    }
}
