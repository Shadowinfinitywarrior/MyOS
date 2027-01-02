#include "kernel.h"
#include "../include/system.h"
#include "../drivers/screen.h"
#include "../drivers/serial.h"
#include "../drivers/framebuffer.h"
#include "../drivers/fbcon.h"
#include "init.h"
#include "scheduler.h"
#include "process.h"
#include "isr.h"
#include "pic.h"
#include "idt.h"
#include "timer.h"
#include "gdt.h"
#include "../include/dbgcmd.h"
#include "tss.h"
#include "paging.h"
#include "pmm.h"
#include "heap.h"
#include "pagefault.h"
#include "acpi.h"
#include "../include/boot_info.h"
#include "../include/printk.h"
#include "../lib/printf.h"
#include <string.h>
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
extern void init_phases_main(void);
extern void syscall_init(void);
extern void syscall_init_64(void);
extern void latency_test_main(void);
extern void serial_printf(const char *fmt, ...);

extern void crash_dump_save(const char *msg, registers_t *regs);
extern void crash_dump_check(void);
extern void stack_protector_init(void);
extern void aslr_init(void);
extern void cpu_enable_security(void);
extern void slab_init(void);
extern void smp_init(void);
extern void fb_init_from_bootinfo(void *fb_info);

/* Global boot info pointer (set by kernel_entry.asm) */
boot_info_t *g_boot_info = NULL;

/* Kernel command line from bootloader */
char *g_kernel_cmdline = NULL;

boot_info_t *boot_info_get(void) { return g_boot_info; }
void boot_info_set(boot_info_t *info) { g_boot_info = info; }

/* Get kernel command line */
char *cmdline_get(void) { return g_kernel_cmdline; }

/* Check if kernel cmdline contains a specific option */
bool cmdline_has_option(const char *opt) {
    if (!g_kernel_cmdline || !opt) return false;
    const char *p = g_kernel_cmdline;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ' ' && *p != '=') p++;
        if (p - start == (int)strlen(opt) && strncmp(start, opt, p - start) == 0) {
            return true;
        }
        if (*p == '=') {
            while (*p && *p != ' ') p++;
        }
    }
    return false;
}

/* Get value of a kernel cmdline option (key=value) */
const char *cmdline_get_option(const char *opt) {
    if (!g_kernel_cmdline || !opt) return NULL;
    const char *p = g_kernel_cmdline;
    size_t opt_len = strlen(opt);
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (strncmp(p, opt, opt_len) == 0 && p[opt_len] == '=') {
            return p + opt_len + 1;
        }
        while (*p && *p != ' ') p++;
    }
    return NULL;
}

/* Render kernel panic screen on framebuffer */
static void kernel_panic_fb(const char *msg) {
    fb_info_t *fb = fb_get_info();
    if (!fb || fb->virt_addr == 0 || fb->width == 0 || fb->height == 0) {
        return; /* No framebuffer available */
    }

    /* Initialize fbcon if not already done */
    static bool fbcon_initialized = false;
    if (!fbcon_initialized) {
        fbcon_init(fb->width, fb->height);
        fbcon_initialized = true;
    }

    /* Red background */
    fbcon_set_color(0xFFFFFF, 0xCC0000);
    fbcon_clear();

    /* Draw panic message */
    fbcon_write("========================================\n");
    fbcon_write("           KERNEL PANIC\n");
    fbcon_write("========================================\n\n");

    if (msg) {
        fbcon_write("Reason: ");
        fbcon_write(msg);
        fbcon_write("\n\n");
    }

    fbcon_write("System halted.\n");
    fbcon_write("========================================\n");

    /* Also flush directly to LFB for immediate visibility */
    fb_flush_all();
}

void kernel_panic(const char *msg, const char *file, int line){
    (void)file;
    (void)line;
    static volatile int in_panic = 0;
    if (in_panic) {
        for (;;) __asm__ volatile("cli; hlt");
    }
    in_panic = 1;
    crash_dump_save(msg, NULL);

    /* Render panic screen on framebuffer if available */
    kernel_panic_fb(msg);

    /* Also output to serial and VGA text mode */
    screen_set_color(15,4);
    screen_write("KERNEL PANIC\n");
    if (msg) screen_write(msg);
    hang();
}

extern char __bss_start[];
extern char __bss_end[];

void kernel_main_64(boot_info_t *boot_info){
    __asm__ volatile ("outb %%al, %%dx" : : "a"(0x41), "d"(0xE9));

    char *bss = __bss_start;
    while (bss < __bss_end) {
        *bss++ = 0;
    }

    if (boot_info) {
        g_boot_info = boot_info;
    }

    serial_init(COM1);
    serial_write('K');
    serial_write('\n');

    /* Initialize printk ring buffer early so all subsequent logs are captured */
    printk_init();

    /* Parse kernel command line from boot info */
    if (boot_info && boot_info->magic == BOOT_INFO_MAGIC && boot_info->cmdline_phys) {
        char *cmdline = (char *)(uintptr_t)boot_info->cmdline_phys;
        printk_info("Kernel command line: %s\n", cmdline);
        /* Store for later parsing by subsystems */
        extern char *g_kernel_cmdline;
        g_kernel_cmdline = cmdline;
    }

    /* Initialize framebuffer from boot info if available (UEFI GOP) */
    if (boot_info && boot_info->magic == BOOT_INFO_MAGIC && boot_info->fb.phys_addr && boot_info->fb.width && boot_info->fb.height) {
        fb_init_from_bootinfo(&boot_info->fb);
    }

    screen_init();
    serial_write('S');
    serial_write('\n');

    screen_write("MyOS starting...\n");
    serial_write('1');
    serial_write('\n');

    screen_write("Kernel loaded at 1MB\n");
    serial_write('2');
    serial_write('\n');

    gdt_init();
    tss_init();
    stack_protector_init();
    aslr_init();
    cpu_enable_security();
    {
        extern void cpu_fpu_avx_init(void);
        extern void mce_init(void);
        extern uint32_t cpu_microcode_revision(void);
        extern void cpuidle_init(void);
        extern void cpufreq_init(void);
        cpu_fpu_avx_init();
        mce_init();
        cpu_microcode_revision();
        cpuidle_init();
        cpufreq_init();
    }
    crash_dump_check();

    /* Initialize PMM from boot info memory map */
    if (boot_info && boot_info->magic == BOOT_INFO_MAGIC && boot_info->mmap_entries && boot_info->mmap_count > 0) {
        kprintf("[BOOT] Boot info: version=%u, mmap_entries=%lu, fb=%ux%u, rsdp=0x%lx\n",
                boot_info->version, (unsigned long)boot_info->mmap_count,
                boot_info->fb.width, boot_info->fb.height,
                (unsigned long)boot_info->acpi_rsdp_phys);

        /* Convert UEFI memory map to E820 format for pmm_init */
        /* We'll create a temporary E820-style array */
        typedef struct {
            uint64_t base;
            uint64_t length;
            uint32_t type;
            uint32_t acpi;
        } __attribute__((packed)) e820_entry_t;

        static e820_entry_t e820_map[128];
        uint64_t e820_count = 0;

        for (uint64_t i = 0; i < boot_info->mmap_count && e820_count < 128; i++) {
            boot_mmap_entry_t *entry = &boot_info->mmap_entries[i];
            /* Only include usable memory (type 7 = conventional) and ACPI reclaim (type 9) */
            if (entry->type == EFI_MEMORY_TYPE_CONVENTIONAL || entry->type == EFI_MEMORY_TYPE_ACPI_RECLAIM) {
                e820_map[e820_count].base = entry->phys_start;
                e820_map[e820_count].length = entry->num_pages * 4096;
                e820_map[e820_count].type = (entry->type == EFI_MEMORY_TYPE_CONVENTIONAL) ? 1 : 3;  /* 1=usable, 3=ACPI reclaim */
                e820_map[e820_count].acpi = 1;
                e820_count++;
            }
        }

        if (e820_count > 0) {
            pmm_init((uint64_t)(uintptr_t)e820_map, e820_count);
        } else {
            kprintf("[BOOT] No usable memory regions found in boot info\n");
            pmm_init(0, 0);
        }
    } else {
        /* Fallback to BIOS E820 at 0x4FF8/0x4FFC */
        uint64_t mmap_ptr = 0;
        uint64_t mmap_cnt = 0;
        {
            uint32_t ptr32 = *(uint32_t*)(uintptr_t)0x4FF8;
            mmap_ptr = (uint64_t)ptr32;
        }
        mmap_cnt = *(uint32_t*)(uintptr_t)0x4FFC;
        kprintf("mmap_ptr=0x%lx cnt=%lu (BIOS E820 fallback)\n", (unsigned long)mmap_ptr, (unsigned long)mmap_cnt);
        pmm_init(mmap_ptr, mmap_cnt);
    }

    /* Reserve the early boot stack (entry sets RSP=0x900000 and works
     * downward) so the PMM never allocates over live boot state. */
    int boot_reserved = pmm_reserve_range(0x8FE000UL, 0x902000UL);
    kprintf("[PMM] reserved boot stack frames: %d\n", boot_reserved);
    heap_init(0,0);
    extern char __kernel_end[];
    kprintf("[KERNEL] __kernel_end=0x%lx\n", (unsigned long)(uintptr_t)__kernel_end);
    kprintf("[KERNEL] HEAP_BASE=0x4000000 (fixed)\n");
    paging_init();
    slab_init();
    kprintf("paging enabled\n");
    kprintf("higher-half kernel\n");
    serial_printf("paging enabled\n");
    /* Interrupt subsystem: PIC remap + IDT + PIT timer.
     * Must run before any sti() so the live PIT IRQ0 is handled. */
    isr_init();
    pic_init();
    idt_init();
    syscall_init();
    syscall_init_64();
    timer_init(1000);
    /* Pass ACPI RSDP from boot info if available */
    if (boot_info && boot_info->magic == BOOT_INFO_MAGIC && boot_info->acpi_rsdp_phys) {
        acpi_init_with_rsdp(boot_info->acpi_rsdp_phys);
    } else {
        acpi_init();
    }
    {
        extern uint32_t acpi_get_ioapic_addr(void);
        extern void ioapic_init(uint32_t ioapic_addr);
        extern void numa_init(void);
        extern int acpi_aml_scan_dsdt(void);
        extern void iommu_init(void);
        uint32_t ioa = acpi_get_ioapic_addr();
        if (ioa) ioapic_init(ioa);
        acpi_aml_scan_dsdt();
        numa_init();
        iommu_init();
    }
    smp_init();

    /* Page fault handler (vector 14) with COW and demand paging support */
    pagefault_init();
    isr_register_handler(14, pagefault_handler);

    /* Process and scheduler subsystem (PID 0 = idle) */
    process_init();
    scheduler_init();

    /* Interrupts must be live before init_phase8(): its device probes and the
     * DHCP discover poll deadlines against timer ticks, and with IF=0 the
     * LAPIC counter never advances, so every wait loop spins forever. The
     * scheduler is not started yet, so a tick only runs scheduler_tick() on
     * the idle context. */
    sti();

    init_phases_main();
    /* Signal APs that initialization is complete */
    extern volatile uint32_t smp_init_complete;
    smp_init_complete = 1;
    /* Hand the CPU to the first runnable process (Desktop).

     * Interrupts must stay masked across the very first context switch:
     * if a timer tick landed right after scheduler_start(), the switch
     * would happen inside the ISR chain and idle would be saved at a
     * tick-dispatch position instead of here, producing a non-deterministic
     * first schedule. We only reach the sti() below once we are switched
     * back to idle, which is exactly what should re-enable interrupts. */
    cli();
    serial_write('X');
    serial_write('\n');
    kprintf("[KERNEL] BSP: calling scheduler_start and scheduler_schedule\n");
#if defined(MYOS_LATENCY)
    /* spawn a thread that will start the latency measurement after the
       scheduler has begun timeslicing – scheduler_start() never returns,
       so we create a short‑lived kernel thread instead. */
    process_t *lat_thread = process_create_kernel("latency_thread",
                                                  latency_thread_func);
    if (lat_thread) {
        lat_thread->priority = 0;
        scheduler_add(lat_thread);
    }
#endif
    scheduler_start();
    kprintf("[KERNEL] BSP: about to call scheduler_schedule (first time)\n");
    scheduler_schedule();
    kprintf("[KERNEL] BSP: first scheduler_schedule returned\n");
    serial_write('Y');
    serial_write('\n');
    kprintf("[KERNEL] BSP: scheduler_schedule returned\n");
    sti();

    for(;;) {
        hlt();
    }
}

static __attribute__((unused)) void latency_thread_func(void)
{
    /* give the scheduler a few ticks to start its timeslicing */
    process_sleep(200);            /* 200 ms ≈ 200 ticks @ 1 kHz */
    latency_test_main();           /* now the scheduler is running */
    process_exit(0);               /* cleanly terminate the thread */
}
