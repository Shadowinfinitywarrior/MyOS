#include "smp.h"
#include "acpi.h"
#include "apic.h"
#include "pmm.h"
#include "paging.h"
#include "timer.h"
#include "security.h"
#include "scheduler.h"
#include "isr.h"
#include "../include/system.h"
#include "../lib/string.h"
#include "../lib/printf.h"

#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define TRAMPOLINE_PHYS     0x8000
#define TRAMPOLINE_SIZE     0x1000
#define AP_STACK_SIZE       8192

#define OFF_STACK_PTR   0x100
#define OFF_CR3         0x108
#define OFF_IDT_PTR     0x110
#define OFF_IDT_PTR_SZ  10
#define OFF_ENTRY       0x120
#define OFF_READY_FLAG  0x128
#define OFF_APIC_ID     0x130

#define MSR_GS_BASE        0xC0000101
#define MSR_KERNEL_GS_BASE 0xC0000102

typedef struct {
    uint16_t limit;
    uint64_t base;
} PACKED smp_idt_ptr_t;

per_cpu_data_t per_cpu_data[MAX_CPUS];

static cpu_info_t cpus[MAX_CPUS];
static int cpu_count = 0;
static volatile uint32_t ap_ready = 0;
volatile uint32_t smp_init_complete = 0;
static volatile uint64_t tlb_shootdown_addr = 0;
static volatile int32_t  tlb_shootdown_pending = 0;
static uint8_t ap_stacks[MAX_CPUS][AP_STACK_SIZE] ALIGNED(16);

extern uint8_t TRAMPOLINE_START[];
extern uint8_t TRAMPOLINE_END[];
extern void syscall_init_64(void);

static void write_msr(uint32_t msr, uint64_t val) {
    __asm__ __volatile__("wrmsr" : : "a"((uint32_t)val), "d"((uint32_t)(val >> 32)), "c"(msr));
}

void ipi_reschedule(uint32_t target_cpu) {
    if (target_cpu >= MAX_CPUS) return;
    if (target_cpu == THIS_CPU()->cpu_id) {
        scheduler_schedule();
        return;
    }
    apic_send_ipi((uint8_t)per_cpu_data[target_cpu].apic_id, IPI_VECTOR_RESCHEDULE);
}

void ipi_reschedule_handler(registers_t *regs) {
    (void)regs;
    apic_eoi();
    kprintf("[IPI] CPU %d: reschedule IPI received\n", THIS_CPU()->cpu_id);
    scheduler_schedule();
}

static void ipi_tlb_shootdown_handler(registers_t *regs) {
    (void)regs;
    uint64_t addr = tlb_shootdown_addr;
    if (addr) {
        __asm__ volatile("invlpg (%0)" :: "r"(addr) : "memory");
    } else {
        __asm__ volatile("movq %%cr3, %%rax\n\tmovq %%rax, %%cr3" ::: "rax", "memory");
    }
    __atomic_sub_fetch(&tlb_shootdown_pending, 1, __ATOMIC_SEQ_CST);
    apic_eoi();
}

void smp_tlb_shootdown(uint64_t vaddr) {
    if (!smp_init_complete || cpu_count <= 1) return;
    uint32_t self = THIS_CPU()->cpu_id;
    tlb_shootdown_addr = vaddr;
    int32_t targets = 0;
    for (int i = 0; i < cpu_count; i++) {
        if ((uint32_t)i != self && cpus[i].active) targets++;
    }
    if (targets == 0) return;

    __atomic_store_n(&tlb_shootdown_pending, targets, __ATOMIC_SEQ_CST);
    for (int i = 0; i < cpu_count; i++) {
        if ((uint32_t)i != self && cpus[i].active) {
            apic_send_ipi(cpus[i].apic_id, IPI_VECTOR_TLB_SHOOTDOWN);
        }
    }
    for (int spin = 0; spin < 50000; spin++) {
        if (__atomic_load_n(&tlb_shootdown_pending, __ATOMIC_SEQ_CST) <= 0) break;
        __asm__ volatile("pause");
    }
}

void ap_main(uint32_t apic_id) {
    uint32_t cpu_id = 0;
    for (int i = 0; i < MAX_CPUS; i++) {
        if (per_cpu_data[i].apic_id == apic_id) {
            cpu_id = i;
            break;
        }
    }

    /* Set up GS base for per-CPU data */
    write_msr(MSR_GS_BASE, (uint64_t)&per_cpu_data[cpu_id]);
    write_msr(MSR_KERNEL_GS_BASE, 0);

    /* Initialize this AP's runqueue lock */
    spinlock_init(&per_cpu_data[cpu_id].rq.lock);
    per_cpu_data[cpu_id].rq.ready_head = NULL;
    per_cpu_data[cpu_id].rq.task_count = 0;
    per_cpu_data[cpu_id].rq.idle_task = NULL;
    per_cpu_data[cpu_id].rq.current = NULL;
    per_cpu_data[cpu_id].rq.tick_count = 0;

    /* Enable APIC and security on this AP */
    apic_init();
    /* Don't initialize LAPIC timer on AP - it causes issues with BSP */
    // timer_init_ap();
    cpu_enable_security();
    syscall_init_64();

    /* Flush TLB */
    __asm__ volatile("movq %cr3, %rax\n\tmovq %rax, %cr3");

    kprintf("[SMP] CPU %d (APIC %d) online, waiting for init...\n", cpu_id, apic_id);

    /* Inherit the BSP's tick count so per-CPU timers don't start at 0. */
    timer_sync_cpu(apic_id, cpus[0].apic_id);

    /* Wait for BSP to complete initialization */
    while (!smp_init_complete) {
        __asm__ volatile("pause");
    }

    sti();
    kprintf("[SMP] CPU %d (APIC %d) entering scheduler\n", cpu_id, apic_id);
    /* ap_main cleared this runqueue above, which can wipe the idle task link
     * the BSP published for this CPU. Re-attach before the first pick. */
    scheduler_cpu_idle_attach(cpu_id);
    scheduler_schedule();
    kprintf("[SMP] CPU %d: scheduler_schedule returned, entering hlt loop\n", cpu_id);

    while (1) {
        hlt();
    }
}

void smp_init(void) {
    memset(cpus, 0, sizeof(cpus));
    memset(per_cpu_data, 0, sizeof(per_cpu_data));

    uint8_t bsp_apic_id = apic_get_id();
    cpus[0].apic_id = bsp_apic_id;
    cpus[0].is_bsp = true;
    cpus[0].active = true;
    cpu_count = 1;

    per_cpu_data[0].self = &per_cpu_data[0];
    per_cpu_data[0].cpu_id = 0;
    per_cpu_data[0].apic_id = bsp_apic_id;
    spinlock_init(&per_cpu_data[0].rq.lock);

    /* Load BSP GS base */
    write_msr(MSR_GS_BASE, (uint64_t)&per_cpu_data[0]);
    write_msr(MSR_KERNEL_GS_BASE, 0);

    /* Register IPI handlers */
    isr_register_handler(IPI_VECTOR_RESCHEDULE, ipi_reschedule_handler);
    isr_register_handler(IPI_VECTOR_TLB_SHOOTDOWN, ipi_tlb_shootdown_handler);

    int acpi_cpus = acpi_get_num_cpus();
    kprintf("[SMP] ACPI reports %d CPU(s)\n", acpi_cpus);
    if (acpi_cpus <= 1) {
        kprintf("[SMP] Uniprocessor mode active\n");
        return;
    }
    if (!apic_detect()) {
        kprintf("[SMP] No APIC available\n");
        return;
    }

    uint32_t tramp_size = (uint32_t)(TRAMPOLINE_END - TRAMPOLINE_START);
    if (tramp_size > TRAMPOLINE_SIZE) tramp_size = TRAMPOLINE_SIZE;
    memcpy((void *)TRAMPOLINE_PHYS, TRAMPOLINE_START, tramp_size);
    paging_map(TRAMPOLINE_PHYS, TRAMPOLINE_PHYS, PAGE_PRESENT | PAGE_WRITE);

    acpi_madt_t *madt = (acpi_madt_t *)acpi_find_table("APIC");
    if (!madt) {
        kprintf("[SMP] No MADT found\n");
        return;
    }

    uint8_t *ptr = madt->entries;
    uint8_t *end = (uint8_t *)madt + madt->header.length;
    int ap_index = 1;

    while (ptr < end && ap_index < MAX_CPUS) {
        uint8_t type = ptr[0];
        uint8_t length = ptr[1];
        if (type == MADT_LOCAL_APIC) {
            madt_local_apic_t *lapic = (madt_local_apic_t *)ptr;
            if ((lapic->flags & 1) && lapic->apic_id != cpus[0].apic_id) {
                per_cpu_data[ap_index].self = &per_cpu_data[ap_index];
                per_cpu_data[ap_index].cpu_id = ap_index;
                per_cpu_data[ap_index].apic_id = lapic->apic_id;
                spinlock_init(&per_cpu_data[ap_index].rq.lock);

                uint8_t *tramp = (uint8_t *)TRAMPOLINE_PHYS;
                uint64_t stack_top = (uint64_t)&ap_stacks[ap_index][AP_STACK_SIZE];
                *(uint64_t *)(tramp + OFF_STACK_PTR) = stack_top;
                *(uint64_t *)(tramp + OFF_CR3) = read_cr3();
                smp_idt_ptr_t idt_ptr;
                __asm__ __volatile__("sidt %0" : "=m"(idt_ptr));
                memcpy(tramp + OFF_IDT_PTR, &idt_ptr, sizeof(idt_ptr));
                *(uint64_t *)(tramp + OFF_ENTRY) = (uint64_t)ap_main;
                ap_ready = 0;
                *(uint64_t *)(tramp + OFF_READY_FLAG) = (uint64_t)&ap_ready;
                *(uint64_t *)(tramp + OFF_APIC_ID) = (uint64_t)lapic->apic_id;

                /* INIT, then the two SIPIs required to leave the AP in the
                 * trampoline. A SIPI vector selects a 256-byte page, so
                 * 0x8000 is vector 0x80. */
                apic_send_ipi(lapic->apic_id, APIC_ICR_INIT);
                timer_sleep(10);
                uint32_t sipi = APIC_ICR_STARTUP | ((TRAMPOLINE_PHYS >> 12) & 0xFF);
                apic_send_ipi(lapic->apic_id, sipi);
                timer_sleep(1);
                apic_send_ipi(lapic->apic_id, sipi);
                timer_sleep(1);

                int timeout = 1000;
                while (!ap_ready && timeout > 0) {
                    timer_sleep(1);
                    timeout--;
                }

                if (ap_ready) {
                    cpus[ap_index].apic_id = lapic->apic_id;
                    cpus[ap_index].active = true;
                    cpus[ap_index].is_bsp = false;
                    cpu_count++;
                    kprintf("[SMP] AP %u started successfully\n", lapic->apic_id);
                } else {
                    kprintf("[SMP] AP %u startup timed out\n", lapic->apic_id);
                }
                ap_index++;
            }
        }
        ptr += length;
    }
    kprintf("[SMP] Total online CPUs: %d\n", cpu_count);
}

int smp_get_cpu_count(void) { return cpu_count; }
uint8_t smp_get_current_id(void) { return apic_get_id(); }
cpu_info_t *smp_get_cpu(int index) {
    if (index >= 0 && index < cpu_count) return &cpus[index];
    return NULL;
}
