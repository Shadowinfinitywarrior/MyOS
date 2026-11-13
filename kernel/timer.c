#include "timer.h"
#include "../kernel/heap.h"
#include "../lib/printf.h"
#include "../kernel/pic.h"
#include "../kernel/isr.h"
#include "../kernel/scheduler.h"
#include "apic.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define MAX_CPUS 256
static volatile uint64_t per_cpu_ticks[MAX_CPUS] = {0};
static uint32_t timer_frequency_hz = 1000;
static int use_apic = 0;
static struct timer_event *timer_list = NULL;

static void timer_callback(registers_t *regs) {
    (void)regs;
    uint8_t cpu = use_apic ? apic_get_id() : 0;
    per_cpu_ticks[cpu]++;
    /* EOI first: scheduler_tick may context-switch inside this ISR and the
     * preempted task's EOI would otherwise be deferred until it is resumed,
     * leaving the LAPIC IS bit set and stalling further periodic ticks. */
    if (use_apic) {
        apic_eoi();
    }
    scheduler_tick();
    timer_tick_process();
}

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
    volatile uint32_t *apic = (volatile uint32_t *)0xFEE00000;

    /* Calibrate the LAPIC timer against PIT channel 0. The LAPIC counts at
     * the (divided) bus clock, not at 1 kHz, so a raw initial count of
     * `frequency` fires ~60x too fast: every kernel timeout (ARP cache, TCP
     * retransmits, sleep()) then expires a fraction of its intended real
     * time. Measure how many LAPIC ticks fit in a 10 ms PIT window instead. */
    outb(0x43, 0x30);                     /* ch0, access lobyte/hibyte, mode 0 */
    outb(0x40, 0xB4);
    outb(0x40, 0x2E);                     /* 11932 counts ~= 9.999 ms */
    apic[APIC_TIMER_DIV/4] = 0x03;        /* divide by 16 */
    apic[APIC_LVT_TIMER/4] = 1u << 16;    /* masked, one-shot */
    apic[APIC_TIMER_INIT/4] = 0xFFFFFFFFu;
    /* Mode 0: OUT sits LOW while the counter runs and goes HIGH at terminal
     * count. Wait for HIGH — the old code waited for LOW and so exited on the
     * very first read-back, measuring a near-zero window and flooring per_ms. */
    uint16_t status = 0;
    for (int guard = 0; guard < 100000000 && !(status & 0x80); guard++) {
        outb(0x43, 0xE2);                 /* read-back: status of ch0 */
        status = inb(0x40);
    }
    uint32_t ticks_in_10ms = 0xFFFFFFFFu - apic[APIC_TIMER_CUR/4];
    uint32_t per_ms = ticks_in_10ms / 10;
    if (per_ms < 100) per_ms = 100;       /* sanity floor */
    apic[APIC_LVT_TIMER/4] = 0x20 | (1 << 17);  /* vector 32, periodic */
    apic[APIC_TIMER_INIT/4] = per_ms;
    kprintf("[TIMER] APIC timer calibrated: %u counts/ms -> %u Hz\n",
            per_ms, timer_frequency_hz);
}

static inline uint64_t current_ticks(void) {
    uint8_t cpu = use_apic ? apic_get_id() : 0;
    return per_cpu_ticks[cpu];
}
uint64_t timer_get_ticks(void) { return current_ticks(); }
uint32_t timer_get_seconds(void) { return (uint32_t)(current_ticks() / 1000); }

void timer_sleep(uint32_t ms) {
    if (ms == 0) {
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
    uint64_t flags = spin_lock_irqsave(&timer_lock);
    uint64_t now = timer_get_ms64();
    struct timer_event **cur = &timer_list;
    while (*cur) {
        struct timer_event *ev = *cur;
        if (ev->expire_ms <= now) {
            *cur = ev->next;
            if (ev->cb) {
                timer_callback_t cb = ev->cb;
                void *arg = ev->arg;
                spin_unlock_irqrestore(&timer_lock, flags);
                cb(arg);
                flags = spin_lock_irqsave(&timer_lock);
            }
            kfree(ev);
        } else {
            cur = &(*cur)->next;
        }
    }
    spin_unlock_irqrestore(&timer_lock, flags);
}
