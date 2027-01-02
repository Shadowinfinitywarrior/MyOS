#include "timer.h"
#include "dbgcmd.h"
#include "../kernel/heap.h"
#include "../lib/printf.h"
#include "../kernel/pic.h"
#include "../kernel/isr.h"
#include "../kernel/scheduler.h"
#include "../kernel/process.h"
#include "apic.h"
#include "../drivers/hpet.h"
#include "../drivers/serial.h"
#include "../kernel/paging.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define MAX_CPUS 256
static volatile uint64_t per_cpu_ticks[MAX_CPUS] = {0};
static uint32_t timer_frequency_hz = 1000;
static int use_apic = 0;
static int use_hpet = 0;
static struct timer_event *timer_list = NULL;
static int hpet_initialized = 0;

/* Timer-exported input diagnostics, defined in the drivers and GUI.
 * The timer (not the mouse/keyboard handler) prints these every 5 seconds. */
extern uint32_t mouse_get_irq12_count(void);
extern uint32_t keyboard_get_irq1_count(void);
extern uint32_t mouse_get_cycle(void);
extern uint32_t mouse_get_events_queued(void);
extern uint32_t mouse_get_events_consumed(void);
extern uint8_t  mouse_get_i8042_status(void);
extern int      input_mouse_x(void);
extern int      input_mouse_y(void);
extern int      input_pending(void);

/* Gate periodic [INPUT_STATS] serial spam behind an explicit debug flag so
 * normal boot and steady-state frame pacing stay quiet. */
static bool g_input_stats_debug = false;

static void timer_callback(registers_t *regs) {
    (void)regs;
    uint8_t cpu = use_apic ? apic_get_id() : 0;
    per_cpu_ticks[cpu]++;

    /* Switch to kernel page directory for APIC access if needed */
    uint64_t old_cr3 = 0;
    if (use_apic) {
        page_directory_t *kernel_dir_ptr = paging_get_kernel_directory();
        __asm__ volatile("mov %%cr3, %0" : "=r"(old_cr3));
        if (old_cr3 != kernel_dir_ptr->pml4_phys) {
            __asm__ volatile("mov %0, %%cr3" :: "r"(kernel_dir_ptr->pml4_phys) : "memory");
        }
        apic_eoi();
        if (old_cr3 != kernel_dir_ptr->pml4_phys) {
            __asm__ volatile("mov %0, %%cr3" :: "r"(old_cr3) : "memory");
        }
    } else {
        /* Send EOI to PIC for PIT interrupt */
        outb(0x20, 0x20);
    }
    scheduler_tick();
    {
        extern void wdt_tick(void);
        wdt_tick();
    }
    timer_tick_process();
    /* Poll the debug serial console (dbgcmd commands for automated tests). */
    dbgcmd_poll();
    {
        extern bool xhci_is_ready(void);
        extern int usb_hid_poll(void);
        if (xhci_is_ready()) usb_hid_poll();
    }

    /* Print input diagnostics every 5 seconds when explicitly enabled. */
    if (g_input_stats_debug) {
        static uint32_t last_stats_ticks = 0;
        uint32_t now = timer_get_ticks();
        if (now - last_stats_ticks >= 5 * 1000) {
            last_stats_ticks = now;
            kprintf("[INPUT_STATS] irq12=%u irq1=%u i8042=0x%02x cycle=%u "
                    "queued=%u consumed=%u cursor=%d,%d gui_pending=%d\n",
                    mouse_get_irq12_count(), keyboard_get_irq1_count(),
                    mouse_get_i8042_status(), mouse_get_cycle(),
                    mouse_get_events_queued(), mouse_get_events_consumed(),
                    input_mouse_x(), input_mouse_y(), input_pending());
        }
    }
}

/* LAPIC counts per millisecond, calibrated once on the BSP. APs program
 * their own local APICs with the same rate in timer_init_ap(). */
static uint32_t apic_timer_per_ms = 0;

static uint64_t timer_snapshot_ticks(void) {
    uint8_t cpu = use_apic ? apic_get_id() : 0;
    uint64_t eflags;
    __asm__ volatile("pushfq; popq %0" : "=r"(eflags));
    __asm__ volatile("cli");
    uint64_t t = per_cpu_ticks[cpu];
    __asm__ volatile("pushq %0; popfq" :: "r"(eflags));
    return t;
}

void timer_init(uint32_t frequency) {
    timer_frequency_hz = frequency;

    if (!apic_detect()) {
        use_apic = 0;
        kprintf("[TIMER] APIC not detected, falling back to PIT\n");
        isr_register_handler(IRQ0, timer_callback);
        pic_clear_mask(0);
        uint32_t divisor = 1193180 / frequency;
        outb(0x43, 0x36);
        outb(0x40, divisor & 0xFF);
        outb(0x40, (divisor >> 8) & 0xFF);
        kprintf("[TIMER] Initialized PIT at %u Hz\n", frequency);
        return;
    }
    use_apic = 1;
    apic_init();
    isr_register_handler(32, timer_callback);

    /* Calibrate the LAPIC timer against PIT channel 0. The LAPIC counts at
     * the (divided) bus clock, not at 1 kHz, so a raw initial count of
     * `frequency` fires ~60x too fast: every kernel timeout (ARP cache, TCP
     * retransmits, sleep()) then expires a fraction of its intended real
     * time. Measure how many LAPIC ticks fit in a 10 ms PIT window instead. */
    outb(0x43, 0x30);                     /* ch0, access lobyte/hibyte, mode 0 */
    outb(0x40, 0xB4);
    outb(0x40, 0x2E);                     /* 11932 counts ~= 9.999 ms */
    apic_reg_write(APIC_TIMER_DIV, 0x03);        /* divide by 16 */
    apic_reg_write(APIC_LVT_TIMER, 1u << 16);    /* masked, one-shot */
    apic_reg_write(APIC_TIMER_INIT, 0xFFFFFFFFu);
    /* Mode 0: OUT sits LOW while the counter runs and goes HIGH at terminal
     * count. Wait for HIGH — the old code waited for LOW and so exited on the
     * very first read-back, measuring a near-zero window and flooring per_ms. */
    uint16_t status = 0;
    for (int guard = 0; guard < 100000000 && !(status & 0x80); guard++) {
        outb(0x43, 0xE2);                 /* read-back: status of ch0 */
        status = inb(0x40);
    }
    uint32_t ticks_in_10ms = 0xFFFFFFFFu - apic_reg_read(APIC_TIMER_CUR);
    uint32_t per_ms = ticks_in_10ms / 10;
    if (per_ms < 100) per_ms = 100;       /* sanity floor */
    apic_timer_per_ms = per_ms;
    apic_reg_write(APIC_LVT_TIMER, 0x20 | (1 << 17));  /* vector 32, periodic */
    apic_reg_write(APIC_TIMER_INIT, per_ms);
    kprintf("[TIMER] APIC timer calibrated: %u counts/ms -> %u Hz\n",
            per_ms, timer_frequency_hz);
}

static inline uint64_t current_ticks(void) {
    uint8_t cpu = use_apic ? apic_get_id() : 0;
    return per_cpu_ticks[cpu];
}
uint64_t timer_get_ticks(void) { return current_ticks(); }

/* Adopt the BSP's tick count so sleeps/timeouts stay monotonic when a
 * process migrates or an AP comes online late (APs otherwise start at 0
 * while the BSP has already accumulated ticks). */
void timer_sync_cpu(uint32_t apic_id, uint32_t src_apic_id) {
    if (apic_id >= MAX_CPUS || src_apic_id >= MAX_CPUS) return;
    per_cpu_ticks[apic_id] = per_cpu_ticks[src_apic_id];
}
uint32_t timer_get_seconds(void) { return (uint32_t)(current_ticks() / 1000); }

/* Program the local APIC timer on an application processor. The BSP's
 * timer_init() ran before SMP startup, so without this each AP's tick
 * counter stayed frozen at 0 and its timer IRQs never fired. */
void timer_init_ap(void) {
    if (!use_apic || apic_timer_per_ms == 0) return;
    isr_register_handler(32, timer_callback);
    apic_reg_write(APIC_TIMER_DIV, 0x03);              /* divide by 16 */
    apic_reg_write(APIC_LVT_TIMER, 0x20 | (1 << 17));   /* vector 32, periodic */
    apic_reg_write(APIC_TIMER_INIT, apic_timer_per_ms);
}

/* Called after ACPI initialization to enable HPET as stable monotonic clock */
void timer_init_hpet(void) {
    if (hpet_initialized) return;
    if (hpet_init() == 0 && hpet_is_available()) {
        use_hpet = 1;
        kprintf("[TIMER] Using HPET as primary time source (%llu Hz)\n",
                (unsigned long long)hpet_get_frequency());
        /* HPET provides stable monotonic time; we still need a periodic
         * interrupt for scheduler_tick. Use LAPIC timer or PIT for that. */
    }
    hpet_initialized = 1;
}

void timer_sleep(uint32_t ms) {
    if (ms == 0) {
        return;
    }
    uint64_t rflags;
    __asm__ volatile("pushfq; popq %0" : "=r"(rflags));
    if ((rflags & (1ULL << 9)) && scheduler_is_running() && process_get_current() != NULL) {
        process_sleep(ms);
        return;
    }
    if (use_hpet) {
        uint64_t start = hpet_get_time_ns();
        uint64_t target = start + (uint64_t)ms * 1000000ULL;
        while (hpet_get_time_ns() < target) {
            __asm__ volatile("pause");
        }
        return;
    }
    uint64_t start = current_ticks();
    while ((current_ticks() - start) < ms) {
        __asm__ volatile("sti; hlt");
    }
}

uint32_t timer_get_ms(void) {
    /* The LAPIC timer is calibrated and armed periodic at timer_frequency_hz,
     * so ticks map linearly: 1 ms == frequency_hz / 1000 ticks. */
    return (uint32_t)timer_get_ms64();
}

uint64_t timer_get_ms64(void) {
    /* Use HPET for stable monotonic time when available */
    if (use_hpet) {
        return hpet_get_time_ns() / 1000000ULL;
    }
    uint64_t t = timer_snapshot_ticks();
    uint64_t ms = t * 1000ULL / timer_frequency_hz;
    return ms;
}

#include "../include/spinlock.h"

static spinlock_t timer_lock = SPINLOCK_INIT;

int timer_add(uint32_t delay_ms, timer_callback_t cb, void *arg) {
    if (!cb) return -1;
    struct timer_event *ev = (struct timer_event *)kmalloc(sizeof(struct timer_event));
    if (!ev) return -1;
    uint64_t flags = spin_lock_irqsave(&timer_lock);
    uint64_t now = timer_get_ms64();
    ev->expire_ms = now + delay_ms;
    ev->cb = cb;
    ev->arg = arg;
    ev->next = timer_list;
    timer_list = ev;
    spin_unlock_irqrestore(&timer_lock, flags);
    return 0;
}

void timer_del(struct timer_event *ev) {
    if (!ev) return;
    uint64_t flags = spin_lock_irqsave(&timer_lock);
    struct timer_event **cur = &timer_list;
    while (*cur) {
        if (*cur == ev) {
            *cur = ev->next;
            spin_unlock_irqrestore(&timer_lock, flags);
            kfree(ev);
            return;
        }
        cur = &(*cur)->next;
    }
    spin_unlock_irqrestore(&timer_lock, flags);
}

void timer_tick_process(void) {
    /* The callback runs with the lock dropped and may call timer_del() /
     * timer_add() on arbitrary events — including the node that `cur`
     * points into or the event itself. Restart the scan from the head
     * after every callback so no stale link pointer is ever dereferenced. */
    uint64_t flags = spin_lock_irqsave(&timer_lock);
    for (;;) {
        uint64_t now = timer_get_ms64();
        struct timer_event **cur = &timer_list;
        struct timer_event *ev = NULL;
        while (*cur) {
            if ((*cur)->expire_ms <= now) { ev = *cur; break; }
            cur = &(*cur)->next;
        }
        if (!ev) break;
        *cur = ev->next;                     /* unlink before the callback */
        timer_callback_t cb = ev->cb;
        void *arg = ev->arg;
        if (cb) {
            kprintf("[TIMER] Calling timer callback %p\n", cb);
            spin_unlock_irqrestore(&timer_lock, flags);
            cb(arg);
            flags = spin_lock_irqsave(&timer_lock);
        }
        /* ev is no longer on the list, so timer_del(ev) inside cb was a
         * no-op and this single kfree cannot double-free. */
        kfree(ev);
    }
    spin_unlock_irqrestore(&timer_lock, flags);
}
