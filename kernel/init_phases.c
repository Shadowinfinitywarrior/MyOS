/*
 * MyOS Kernel Initialization Phases
 * ==================================
 * This file consolidates all kernel initialization into clearly documented phases.
 * The boot sequence follows this order:
 *
 * Phase 0: Early Assembly Setup (kernel_entry.asm)
 *   - Set up initial stack
 *   - Save boot_info pointer from UEFI/BIOS
 *   - Jump to kernel_main_64
 *
 * Phase 1: Core Kernel Initialization (kernel_main_64 in kernel.c)
 *   - GDT/IDT/TSS setup
 *   - Memory detection (E820 or UEFI memory map)
 *   - Physical memory manager (PMM)
 *   - Page tables and virtual memory (paging)
 *   - Heap allocator
 *   - Interrupt handling (ISR, PIC, APIC)
 *   - Timer calibration (APIC or PIT)
 *   - ACPI initialization (RSDP, FADT, MADT, HPET)
 *   - SMP initialization (AP startup via INIT-SIPI-SIPI)
 *   - Page fault handler with COW
 *   - Process subsystem (PID 0 = idle)
 *   - Scheduler initialization
 *   - Enable interrupts (STI)
 *
 * Phase 2: Core Services (init_phase_core)
 *   - VFS + devfs + ramfs root filesystem
 *   - NovaFS extent filesystem
 *   - Package management (dpkg)
 *   - VirtIO block/net devices
 *   - Network stack: DHCP, DNS, ARP
 *   - Unix domain sockets
 *   - Input devices: keyboard, mouse, USB
 *
 * Phase 3: Driver Initialization (init_phase_drivers)
 *   - Driver core registry
 *   - PCI bus enumeration
 *   - PS/2 controller
 *   - IDE/SATA/AHCI storage
 *   - Network: e1000, virtio-net
 *   - Audio: HDA, AC97
 *   - Power/Network status subsystem
 *   - HPET timer (stable monotonic clock)
 *   - Watchdog timer
 *   - GPIO, I2C, SPI
 *   - Framebuffer + fbcon (console on GPU)
 *
 * Phase 4: Userspace Preparation (init_phase_userspace)
 *   - Populate /sbin with system daemons (myinit, devmgr, logd, netmgr, audiosrv, powersrv, mountd)
 *   - Populate /bin with user programs (hello, forkdemo, stacktrip, sh, cat, echo, date, uname, kill, touch, calc, env, version, help)
 *   - Spawn PID 1 (myinit)
 *   - Launch graphical desktop (desktop_boot)
 *
 * Phase 5: Idle Loop
 *   - scheduler_start() begins multitasking
 *   - CPU enters idle loop (HLT) when no runnable tasks
 */

#include "../lib/string.h"
#include "../include/system.h"
#include "unix_socket.h"
#include "../drivers/keyboard.h"
#include "../drivers/mouse.h"
#include "../drivers/usb.h"
#include "../drivers/framebuffer.h"
#include "gpt.h"
#include "process.h"
#include "scheduler.h"
#include "../lib/printf.h"
#include "../drivers/serial.h"
#include "../drivers/virtio.h"
#include "../drivers/virtio_blk.h"
#include "../drivers/virtio_net.h"
#include "../drivers/driver.h"
#include "../drivers/ps2.h"
#include "../drivers/hpet.h"
#include "../drivers/wdt.h"
#include "../drivers/i2c.h"
#include "../drivers/spi.h"
#include "../drivers/ide.h"
#include "../drivers/sdmmc.h"
#include "../drivers/e1000.h"
#include "../drivers/hda.h"
#include "../drivers/ac97.h"
#include "../drivers/pci.h"
#include "../fs/vfs.h"
#include "../fs/devfs.h"
#include "../fs/ramfs.h"
#include "../fs/procfs.h"
#include "../fs/sysfs.h"
#include "../net/net.h"
#include "../drivers/fbcon.h"
#include "../drivers/hpet.h"
#include "../drivers/gpio.h"
#include "../kernel/timer.h"
#include "unix_socket.h"
#include "socket.h"

extern void socket_init(void);
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

extern const uint8_t _binary_ascii_txt_start[];
extern const uint8_t _binary_ascii_txt_end[];

extern void serial_printf(const char *fmt, ...);
extern void gpt_init_storage(void);
extern void screen_init(void);
extern void screen_clear(void);
extern void desktop_boot(void);

/* Embedded user-space programs */
extern const uint8_t _binary_build_user_hello_elf_start[];
extern const uint8_t _binary_build_user_hello_elf_end[];
extern const uint8_t _binary_build_user_forkdemo_elf_start[];
extern const uint8_t _binary_build_user_forkdemo_elf_end[];
extern const uint8_t _binary_build_user_stacktrip_elf_start[];
extern const uint8_t _binary_build_user_stacktrip_elf_end[];
extern const uint8_t _binary_build_user_sh_elf_start[];
extern const uint8_t _binary_build_user_sh_elf_end[];
extern const uint8_t _binary_build_user_cat_elf_start[];
extern const uint8_t _binary_build_user_cat_elf_end[];
extern const uint8_t _binary_build_user_echo_elf_start[];
extern const uint8_t _binary_build_user_echo_elf_end[];
extern const uint8_t _binary_build_user_date_elf_start[];
extern const uint8_t _binary_build_user_date_elf_end[];
extern const uint8_t _binary_build_user_uname_elf_start[];
extern const uint8_t _binary_build_user_uname_elf_end[];
extern const uint8_t _binary_build_user_kill_elf_start[];
extern const uint8_t _binary_build_user_kill_elf_end[];
extern const uint8_t _binary_build_user_touch_elf_start[];
extern const uint8_t _binary_build_user_touch_elf_end[];
extern const uint8_t _binary_build_user_calc_elf_start[];
extern const uint8_t _binary_build_user_calc_elf_end[];
extern const uint8_t _binary_build_user_env_elf_start[];
extern const uint8_t _binary_build_user_env_elf_end[];
extern const uint8_t _binary_build_user_version_elf_start[];
extern const uint8_t _binary_build_user_version_elf_end[];
extern const uint8_t _binary_build_user_help_elf_start[];
extern const uint8_t _binary_build_user_help_elf_end[];
extern const uint8_t _binary_build_user_memhog_elf_start[];
extern const uint8_t _binary_build_user_memhog_elf_end[];
extern const uint8_t _binary_build_user_dtest_elf_start[];
extern const uint8_t _binary_build_user_dtest_elf_end[];
extern const uint8_t _binary_build_user_myinit_elf_start[];
extern const uint8_t _binary_build_user_myinit_elf_end[];
extern const uint8_t _binary_build_user_devmgr_elf_start[];
extern const uint8_t _binary_build_user_devmgr_elf_end[];
extern const uint8_t _binary_build_user_logd_elf_start[];
extern const uint8_t _binary_build_user_logd_elf_end[];
extern const uint8_t _binary_build_user_netmgr_elf_start[];
extern const uint8_t _binary_build_user_netmgr_elf_end[];
extern const uint8_t _binary_build_user_audiosrv_elf_start[];
extern const uint8_t _binary_build_user_audiosrv_elf_end[];
extern const uint8_t _binary_build_user_powersrv_elf_start[];
extern const uint8_t _binary_build_user_powersrv_elf_end[];
extern const uint8_t _binary_build_user_mountd_elf_start[];
extern const uint8_t _binary_build_user_mountd_elf_end[];
extern const uint8_t _binary_build_user_installer_elf_start[];
extern const uint8_t _binary_build_user_installer_elf_end[];
extern const uint8_t _binary_build_user_installer_test_elf_start[];
extern const uint8_t _binary_build_user_installer_test_elf_end[];
extern const uint8_t _binary_build_user_dmesg_elf_start[];
extern const uint8_t _binary_build_user_dmesg_elf_end[];

/* Phase 2.5 — on-demand user-program launcher */
void run_user_program(const char *name) {
    const uint8_t *start, *end;

    if (strcmp(name, "hello") == 0) {
        start = _binary_build_user_hello_elf_start;
        end = _binary_build_user_hello_elf_end;
    } else if (strcmp(name, "forkdemo") == 0) {
        start = _binary_build_user_forkdemo_elf_start;
        end = _binary_build_user_forkdemo_elf_end;
    } else if (strcmp(name, "stacktrip") == 0) {
        start = _binary_build_user_stacktrip_elf_start;
        end = _binary_build_user_stacktrip_elf_end;
    } else if (strcmp(name, "sh") == 0) {
        start = _binary_build_user_sh_elf_start;
        end = _binary_build_user_sh_elf_end;
    } else if (strcmp(name, "cat") == 0) {
        start = _binary_build_user_cat_elf_start;
        end = _binary_build_user_cat_elf_end;
    } else if (strcmp(name, "echo") == 0) {
        start = _binary_build_user_echo_elf_start;
        end = _binary_build_user_echo_elf_end;
    } else if (strcmp(name, "date") == 0) {
        start = _binary_build_user_date_elf_start;
        end = _binary_build_user_date_elf_end;
    } else if (strcmp(name, "uname") == 0) {
        start = _binary_build_user_uname_elf_start;
        end = _binary_build_user_uname_elf_end;
    } else if (strcmp(name, "kill") == 0) {
        start = _binary_build_user_kill_elf_start;
        end = _binary_build_user_kill_elf_end;
    } else if (strcmp(name, "touch") == 0) {
        start = _binary_build_user_touch_elf_start;
        end = _binary_build_user_touch_elf_end;
    } else if (strcmp(name, "calc") == 0) {
        start = _binary_build_user_calc_elf_start;
        end = _binary_build_user_calc_elf_end;
    } else if (strcmp(name, "env") == 0) {
        start = _binary_build_user_env_elf_start;
        end = _binary_build_user_env_elf_end;
    } else if (strcmp(name, "version") == 0) {
        start = _binary_build_user_version_elf_start;
        end = _binary_build_user_version_elf_end;
    } else if (strcmp(name, "help") == 0) {
        start = _binary_build_user_help_elf_start;
        end = _binary_build_user_help_elf_end;
    } else if (strcmp(name, "installer") == 0) {
        start = _binary_build_user_installer_elf_start;
        end = _binary_build_user_installer_elf_end;
    } else if (strcmp(name, "installer_test") == 0) {
        start = _binary_build_user_installer_test_elf_start;
        end = _binary_build_user_installer_test_elf_end;
    } else if (strcmp(name, "dmesg") == 0) {
        start = _binary_build_user_dmesg_elf_start;
        end = _binary_build_user_dmesg_elf_end;
    } else if (strcmp(name, "memhog") == 0) {
        start = _binary_build_user_memhog_elf_start;
        end = _binary_build_user_memhog_elf_end;
    } else if (strcmp(name, "dtest") == 0) {
        start = _binary_build_user_dtest_elf_start;
        end = _binary_build_user_dtest_elf_end;
    } else {
        kprintf("Unknown program '%s' (try hello, forkdemo, stacktrip, sh, cat, echo, date, uname, kill, touch, calc, env, version, help)\n",
                name);
        return;
    }
    kprintf("[PHASE2.5] Launcher: starting user program '%s'\n", name);
    process_create_user(name, start, (uint64_t)(end - start));
}

/* ========================================================================
 * PHASE 2: Core Services
 * ======================================================================== */
static vfs_node_t *init_phase_core(void) {
    kprintf("[PHASE2] Core services initialization\n");
    serial_printf("[PHASE2] calling ramfs_init\n");

    vfs_node_t *root = ramfs_init();
    serial_printf("[PHASE2] ramfs_init done root=0x%lx\n", (uint64_t)root);
    vfs_node_t *dev = devfs_init();
    procfs_init(root);
    /* Section D subsystems */
    { extern void sched_ext_init(void); sched_ext_init(); }
    { extern void threads_init(void); threads_init(); }
    { extern void sync_init(void); sync_init(); }
    { extern void rlimit_init(void); rlimit_init(); }
    { extern void signal_init(void); signal_init(); }
    serial_printf("[PHASE2] devfs_init done dev=0x%lx\n", (uint64_t)dev);
    ramfs_mount_dev(root, dev);
    vfs_set_root(root);
    kprintf("[VFS] Root filesystem initialized with /dev\n");

    /* Initialize NovaFS extent filesystem and mount at /nova */
    extern int novafs_init(void);
    novafs_init();

    /* Initialize Debian apt/dpkg package management subsystem */
    extern void pkg_init(void);
    pkg_init();

    virtio_init();
    virtio_blk_init();
    {
        uint64_t bcap = virtio_blk_get_capacity();
        if (bcap) {
            uint8_t probe[512];
            if (virtio_blk_read(0, 1, probe) == 0) {
                uint32_t sum = 0;
                for (int i = 0; i < 512; i++) sum += probe[i];
                kprintf("[VIRTIO-BLK] selftest sector0 read ok (%llu sectors) magic=%02x%02x%02x%02x sum=%u\n",
                        (unsigned long long)bcap, probe[0], probe[1], probe[2], probe[3], sum);
            } else {
                kprintf("[VIRTIO-BLK] selftest sector0 read FAILED\n");
            }
        } else {
            kprintf("[VIRTIO-BLK] selftest skipped: no device\n");
        }
    }
    /* Swap device (C10): a Linux-swap GPT partition on the virtio disk. */
    {
        extern bool swap_init(void);
        swap_init();
    }
    /* Probe NICs in priority order before DHCP: virtio-net -> Intel e1000 -> NE2000 */
    virtio_net_init();
    if (!net_current_driver) {
        extern int e1000_init(void);
        e1000_init();
    }
    if (!net_current_driver) {
        extern int ne2k_probe(void);
        ne2k_probe();
    }
    sysfs_init(root);

    /* Bring up the network: DHCP lease + DNS forwarder */
    {
        extern void dhcp_init(void);
        extern int  dhcp_discover(void);
        extern uint32_t dhcp_get_ip(void);
        extern void dns_set_server(uint32_t ip);
        extern void ip_set_my_ip(uint32_t ip);
        extern void arp_set_my_ip(uint32_t ip);
        ip_set_my_ip(0);
        arp_set_my_ip(0);
        dhcp_init();
        if (dhcp_discover() == 0) {
            uint32_t ip = dhcp_get_ip();
            ip_set_my_ip(ip);
            arp_set_my_ip(ip);
            kprintf("[NET] DHCP lease %u.%u.%u.%u\n",
                    (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
                    (ip >> 8) & 0xFF, ip & 0xFF);
            dns_set_server(0x0A000203u);   /* QEMU user-net DNS: 10.0.2.3 */
            kprintf("[NET] DNS server 10.0.2.3\n");
        } else {
            kprintf("[NET] DHCP failed (no lease)\n");
        }
    }

    socket_init();

    keyboard_init();
    mouse_init();
    usb_init();

    kprintf("[PHASE2] Core services complete\n");
    return root;
}

/* ========================================================================
 * PHASE 3: Driver Initialization
 * ======================================================================== */
static void init_phase_drivers(void) {
    kprintf("[PHASE3] Driver initialization\n");

    extern void driver_seed_core(void);
    extern void pci_init(void);
    extern int ide_init(void);
    extern int e1000_init(void);
    extern int hda_init(void);
    extern void ac97_probe(void);
    extern void power_net_init(void);
    extern void timer_init_hpet(void);
    extern void fb_init(void);

    driver_seed_core();
    pci_init();
    ps2_init();
    ide_init();
    /* ATA disks were invisible to userspace until now: devfs_init ran before
     * detection, so register the /dev/sd* nodes the installer opens. */
    {
        extern void devfs_register_blocks(void);
        devfs_register_blocks();
    }
    if (!net_current_driver) e1000_init();
    hda_init();
    ac97_probe();
    power_net_init();
    timer_init_hpet();
    wdt_init();
    sdmmc_init();
    i2c_init();
    spi_init();
    gpio_init();

    fb_init();
    screen_init(); // Re-initialize screen to pick up fbcon!
    driver_seed_core();

    {
        int nics = 0;
        for (int i = 0; i < pci_device_count(); i++) {
            const pci_device_t *d = pci_get_device(i);
            if (!d || d->class_code != 0x02 || d->subclass != 0x00) continue;
            nics++;
            kprintf("[PCI-ETH] %02x:%02x.%u %04x:%04x irq=%u bar0=0x%x bar1=0x%x\n",
                    d->loc.bus, d->loc.slot, d->loc.func,
                    d->vendor, d->device, d->irq_line, d->bars[0], d->bars[1]);
        }
        kprintf("[PCI-ETH] %d ethernet controller(s) found\n", nics);
    }

    kprintf("[PHASE3] Driver initialization complete\n");
}

/* ========================================================================
 * PHASE 4: Userspace Preparation
 * ======================================================================== */
static void init_phase_userspace(vfs_node_t *root) {
    kprintf("[DEBUG] init_phase_userspace entered\n");
    kprintf("[PHASE4] Userspace preparation\n");

    /* Populate ramfs. /sbin holds background daemons that myinit starts;
     * /bin holds the interactive programs, so the paths myinit execve()s
     * actually resolve. */
    vfs_node_t *sbin = ramfs_create_dir(root, "sbin");
    vfs_node_t *bin = ramfs_create_dir(root, "bin");

    vfs_node_t *f;
    f = ramfs_create_file(sbin, "myinit");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_myinit_elf_end - _binary_build_user_myinit_elf_start), _binary_build_user_myinit_elf_start);

    f = ramfs_create_file(sbin, "devmgr");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_devmgr_elf_end - _binary_build_user_devmgr_elf_start), _binary_build_user_devmgr_elf_start);

    f = ramfs_create_file(sbin, "logd");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_logd_elf_end - _binary_build_user_logd_elf_start), _binary_build_user_logd_elf_start);

    f = ramfs_create_file(sbin, "netmgr");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_netmgr_elf_end - _binary_build_user_netmgr_elf_start), _binary_build_user_netmgr_elf_start);

    f = ramfs_create_file(sbin, "audiosrv");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_audiosrv_elf_end - _binary_build_user_audiosrv_elf_start), _binary_build_user_audiosrv_elf_start);

    f = ramfs_create_file(sbin, "powersrv");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_powersrv_elf_end - _binary_build_user_powersrv_elf_start), _binary_build_user_powersrv_elf_start);

    f = ramfs_create_file(sbin, "mountd");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_mountd_elf_end - _binary_build_user_mountd_elf_start), _binary_build_user_mountd_elf_start);

    f = ramfs_create_file(bin, "hello");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_hello_elf_end - _binary_build_user_hello_elf_start), _binary_build_user_hello_elf_start);

    f = ramfs_create_file(bin, "forkdemo");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_forkdemo_elf_end - _binary_build_user_forkdemo_elf_start), _binary_build_user_forkdemo_elf_start);

    f = ramfs_create_file(bin, "stacktrip");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_stacktrip_elf_end - _binary_build_user_stacktrip_elf_start), _binary_build_user_stacktrip_elf_start);

    f = ramfs_create_file(bin, "sh");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_sh_elf_end - _binary_build_user_sh_elf_start), _binary_build_user_sh_elf_start);

    f = ramfs_create_file(bin, "cat");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_cat_elf_end - _binary_build_user_cat_elf_start), _binary_build_user_cat_elf_start);

    f = ramfs_create_file(bin, "echo");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_echo_elf_end - _binary_build_user_echo_elf_start), _binary_build_user_echo_elf_start);

    f = ramfs_create_file(bin, "date");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_date_elf_end - _binary_build_user_date_elf_start), _binary_build_user_date_elf_start);

    f = ramfs_create_file(bin, "uname");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_uname_elf_end - _binary_build_user_uname_elf_start), _binary_build_user_uname_elf_start);

    f = ramfs_create_file(bin, "kill");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_kill_elf_end - _binary_build_user_kill_elf_start), _binary_build_user_kill_elf_start);

    f = ramfs_create_file(bin, "touch");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_touch_elf_end - _binary_build_user_touch_elf_start), _binary_build_user_touch_elf_start);

    f = ramfs_create_file(bin, "calc");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_calc_elf_end - _binary_build_user_calc_elf_start), _binary_build_user_calc_elf_start);

    f = ramfs_create_file(bin, "env");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_env_elf_end - _binary_build_user_env_elf_start), _binary_build_user_env_elf_start);

    f = ramfs_create_file(bin, "version");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_version_elf_end - _binary_build_user_version_elf_start), _binary_build_user_version_elf_start);

    f = ramfs_create_file(bin, "help");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_help_elf_end - _binary_build_user_help_elf_start), _binary_build_user_help_elf_start);

    f = ramfs_create_file(bin, "installer");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_installer_elf_end - _binary_build_user_installer_elf_start), _binary_build_user_installer_elf_start);

    f = ramfs_create_file(bin, "installer_test");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_installer_test_elf_end - _binary_build_user_installer_test_elf_start), _binary_build_user_installer_test_elf_start);

    f = ramfs_create_file(bin, "dmesg");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_dmesg_elf_end - _binary_build_user_dmesg_elf_start), _binary_build_user_dmesg_elf_start);

    f = ramfs_create_file(bin, "memhog");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_memhog_elf_end - _binary_build_user_memhog_elf_start), _binary_build_user_memhog_elf_start);

    f = ramfs_create_file(bin, "dtest");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_dtest_elf_end - _binary_build_user_dtest_elf_start), _binary_build_user_dtest_elf_start);

    kprintf("[VFS] Populated /sbin and /bin with system daemons and user programs\n");

    /* Spawn PID 1 (myinit) */
    kprintf("[PHASE4] Spawning PID 1 myinit...\n");
    process_create_user("myinit",
                        _binary_build_user_myinit_elf_start,
                        (uint64_t)(_binary_build_user_myinit_elf_end -
                                   _binary_build_user_myinit_elf_start));

    kprintf("[PHASE4] Userspace preparation complete\n");
}

/* ========================================================================
 * Main initialization entry point (called from kernel.c after STI)
 * ======================================================================== */
void init_phases_main(void) {
    kprintf("[INIT] Starting phased initialization\n");

    /* Phase 2: Core Services (VFS, network, input) */
    vfs_node_t *root = init_phase_core();

    /* Phase 3: Driver Initialization */
    init_phase_drivers();

    /* Phase 4: Userspace Preparation */
    init_phase_userspace(root);

    /* Start graphical desktop */
    desktop_boot();

    kprintf("[INIT] All phases complete\n");
}