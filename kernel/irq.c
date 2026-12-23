#include "irq.h"
#include "isr.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

/* irq_install_handler() used to be a no-op: handlers were silently dropped.
 * IRQ numbers map onto the ISA IRQ vectors (IRQ0..IRQ15 -> vectors 32..47);
 * the isr layer already dispatches those, so keep a small table of legacy
 * void(*)(void) handlers and invoke them from one shared ISR stub. */
#define MAX_IRQ_HANDLERS 16
static void (*irq_handlers[MAX_IRQ_HANDLERS])(void);

/* One trampoline per IRQ slot so the handler index reaches the stub. */
#define DEFINE_IRQ_TRAMPOLINE(n) \
    static void irq_tramp_##n(registers_t *regs) { \
        (void)regs; \
        if (irq_handlers[n]) irq_handlers[n](); \
    }
DEFINE_IRQ_TRAMPOLINE(0)  DEFINE_IRQ_TRAMPOLINE(1)
DEFINE_IRQ_TRAMPOLINE(2)  DEFINE_IRQ_TRAMPOLINE(3)
DEFINE_IRQ_TRAMPOLINE(4)  DEFINE_IRQ_TRAMPOLINE(5)
DEFINE_IRQ_TRAMPOLINE(6)  DEFINE_IRQ_TRAMPOLINE(7)
DEFINE_IRQ_TRAMPOLINE(8)  DEFINE_IRQ_TRAMPOLINE(9)
DEFINE_IRQ_TRAMPOLINE(10) DEFINE_IRQ_TRAMPOLINE(11)
DEFINE_IRQ_TRAMPOLINE(12) DEFINE_IRQ_TRAMPOLINE(13)
DEFINE_IRQ_TRAMPOLINE(14) DEFINE_IRQ_TRAMPOLINE(15)

static void (*const irq_tramps[MAX_IRQ_HANDLERS])(registers_t *) = {
    irq_tramp_0,  irq_tramp_1,  irq_tramp_2,  irq_tramp_3,
    irq_tramp_4,  irq_tramp_5,  irq_tramp_6,  irq_tramp_7,
    irq_tramp_8,  irq_tramp_9,  irq_tramp_10, irq_tramp_11,
    irq_tramp_12, irq_tramp_13, irq_tramp_14, irq_tramp_15,
};

void irq_init(void) {
    for (int i = 0; i < MAX_IRQ_HANDLERS; i++) irq_handlers[i] = NULL;
    kprintf("[IRQ] Initialized\n");
}

void irq_install_handler(int irq, void (*handler)(void)) {
    if (irq < 0 || irq >= MAX_IRQ_HANDLERS) return;
    irq_handlers[irq] = handler;
    isr_register_handler((uint8_t)(IRQ0 + irq), irq_tramps[irq]);
}

void irq_uninstall_handler(int irq) {
    if (irq < 0 || irq >= MAX_IRQ_HANDLERS) return;
    irq_handlers[irq] = NULL;
}
