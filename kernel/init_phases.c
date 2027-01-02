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

#include "../include/boot_info.h"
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
#include "../drivers/acpi_pm.h"
#include "../drivers/ahci.h"
#include "../drivers/e1000.h"
#include "../drivers/hda.h"
#include "../drivers/pci.h"
#include "../fs/vfs.h"
#include "../fs/devfs.h"
#include "../fs/ramfs.h"
#include "../fs/procfs.h"
#include "../fs/sysfs.h"
#include "../fs/bcache.h"
#include "../fs/fat16.h"
#include "../fs/ext2.h"
#include "../include/blkdev.h"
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
extern const uint8_t _binary_build_user_ktest_elf_start[];
extern const uint8_t _binary_build_user_ktest_elf_end[];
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
    } else if (strcmp(name, "ktest") == 0) {
        start = _binary_build_user_ktest_elf_start;
        end = _binary_build_user_ktest_elf_end;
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
    {
        extern boot_info_t *boot_info_get(void);
        boot_info_t *bi = boot_info_get();
        if (bi && bi->magic == BOOT_INFO_MAGIC) {
            if (bi->secure_boot_verified) {
                kprintf("[BOOT] Secure Boot signature verified\n");
            }
            if (bi->measured_boot) {
                kprintf("[TPM/MEASURED] Boot chain SHA-256=%02x%02x%02x%02x%02x%02x%02x%02x\n",
                        bi->pcr_boot_hash[0], bi->pcr_boot_hash[1],
                        bi->pcr_boot_hash[2], bi->pcr_boot_hash[3],
                        bi->pcr_boot_hash[4], bi->pcr_boot_hash[5],
                        bi->pcr_boot_hash[6], bi->pcr_boot_hash[7]);
            }
            if (bi->boot_mode == 1) {
                kprintf("[BOOT] Safe Mode active (minimal drivers)\n");
            } else if (bi->boot_mode == 2) {
                kprintf("[RECOVERY] Recovery mode requested\n");
            }
            if (bi->initrd_phys && bi->initrd_size >= 512) {
                vfs_node_t *ird = ramfs_create_dir(root, "initrd");
                const uint8_t *tar = (const uint8_t *)(uintptr_t)bi->initrd_phys;
                uint64_t off = 0;
                int loaded = 0;
                while (off + 512 <= bi->initrd_size) {
                    const uint8_t *hdr = tar + off;
                    if (hdr[0] == 0) break;
                    uint64_t fsz = 0;
                    for (int k = 124; k < 136 && hdr[k] >= '0' && hdr[k] <= '7'; k++) {
                        fsz = (fsz << 3) | (uint64_t)(hdr[k] - '0');
                    }
                    off += 512;
                    if (hdr[156] == '0' || hdr[156] == '\0') {
                        const char *name = (const char *)hdr;
                        const char *base = name;
                        for (const char *p = name; *p; p++) {
                            if (*p == '/') base = p + 1;
                        }
                        if (*base && ird && off + fsz <= bi->initrd_size) {
                            vfs_node_t *fn = ramfs_create_file(ird, base);
                            if (fn && fsz > 0) {
                                vfs_write(fn, 0, (uint32_t)fsz, (uint8_t *)(tar + off));
                            }
                            loaded++;
                        }
                    }
                    off += ((fsz + 511ULL) & ~511ULL);
                }
                kprintf("[INITRD] Loaded %d file(s) from initial RAM disk (%llu bytes)\n",
                        loaded, (unsigned long long)bi->initrd_size);
            }
        }
    }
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

    pci_init();
    keyboard_init();
    mouse_init();
    usb_init();
    {
        extern int usb_hid_init(void);
        usb_hid_init();
    }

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
    extern int hda_init(void);
    extern void ac97_probe(void);
    extern void power_net_init(void);
    extern void timer_init_hpet(void);
    extern void fb_init(void);
    extern void virtio_gpu_init(void);

    driver_seed_core();
    pci_init();
    /* ps2_init() intentionally not called: keyboard.c and mouse.c are the only
     * code that sets up the i8042. ps2_init() runs after mouse_init() and
     * disables both PS/2 ports (0xAD, 0xA7), then bails on the self-test
     * without re-enabling them, leaving IRQ12 dead and the mouse frozen. */
    ide_init();
    {
        extern void blkdev_init(void);
        extern void bcache_init(void);
        extern void blkdev_register_ata_disks(void);
        extern void blkdev_register_virtio_blk(void);
        blkdev_init();
        bcache_init();
        blkdev_register_ata_disks();
        blkdev_register_virtio_blk();

        int esp_mounted = 0;
        int home_mounted = 0;
        for (int i = 0; i < blkdev_count(); i++) {
            block_device_t *bd = blkdev_at(i);
            const char *ftype = bd ? fat_probe(bd) : NULL;
            if (!ftype) continue;
            if (!esp_mounted && bd->name[0] != 'v') {
                vfs_node_t *root_dir = vfs_resolve_path("/");
                vfs_node_t *esp = root_dir ? ramfs_create_dir(root_dir, "esp") : NULL;
                vfs_node_t *froot = fat_mount(bd);
                if (esp && froot) {
                    esp->mount = froot;
                    esp_mounted = 1;
                    kprintf("[FAT] Mounted %s (%s) on /esp\n", bd->name, ftype);
                    vfs_node_t *kf = vfs_resolve_path("/esp/kernel.bin");
                    if (kf) {
                        kprintf("[FAT] Verified /esp/kernel.bin (%llu bytes)\n",
                                (unsigned long long)kf->length);
                    }
                }
            } else if (!home_mounted && bd->name[0] == 'v') {
                vfs_node_t *home_dir = vfs_resolve_path("/home");
                if (!home_dir) {
                    vfs_node_t *root_dir = vfs_resolve_path("/");
                    if (root_dir) home_dir = ramfs_create_dir(root_dir, "home");
                }
                vfs_node_t *froot = fat_mount(bd);
                if (home_dir && froot) {
                    home_dir->mount = froot;
                    home_mounted = 1;
                    kprintf("[FAT] Mounted persistent %s (%s) on /home\n", bd->name, ftype);
                }
            }
        }
        for (int i = 0; i < blkdev_count(); i++) {
            block_device_t *bd = blkdev_at(i);
            const char *etype = bd ? ext2_probe(bd) : NULL;
            if (etype) {
                vfs_node_t *root_dir = vfs_resolve_path("/");
                vfs_node_t *mp = root_dir ? ramfs_create_dir(root_dir, "ext2") : NULL;
                vfs_node_t *eroot = ext2_mount(bd);
                if (mp && eroot) {
                    mp->mount = eroot;
                    kprintf("[EXT2] Mounted %s on /ext2\n", bd->name);
                    vfs_node_t *hf = vfs_resolve_path("/ext2/hello.txt");
                    if (hf && hf->read) {
                        char ebuf[64];
                        int n = hf->read(hf, 0, sizeof(ebuf) - 1, ebuf);
                        if (n > 0) {
                            ebuf[n] = '\0';
                            kprintf("[EXT2] Read /ext2/hello.txt: %s", ebuf);
                        }
                    }
                }
                break;
            }
        }
    }
    /* Probe AHCI SATA controller (PCI class 0x01, subclass 0x06) and NVMe (0x01/0x08)
     * BEFORE devfs_register_blocks() so ahci0 and nvme0n1 appear in /dev/. */
    {
        extern int ahci_probe(void);
        extern int nvme_probe(void);
        ahci_probe();
        nvme_probe();
    }
    /* Register /dev/<name> nodes for every discovered block device (sda, vda,
     * ahci0, nvme0n1, partitions). devfs_init() ran in PHASE2 before detection. */
    {
        extern void devfs_register_blocks(void);
        devfs_register_blocks();
    }
    hda_init();
    ac97_probe();
    power_net_init();
    timer_init_hpet();
    wdt_init();
    { extern void csprng_init(void); csprng_init(); }
    { extern void audit_init(void); audit_init(); }
    { extern void keyring_init(void); keyring_init(); }
    { extern void perm_init(void); perm_init(); }
    { extern void av_init(void); av_init(); }
    { extern void fsnotify_init(void); fsnotify_init(); }
    { extern void fw_init(void); fw_init(); }
    { extern void route_init(void); route_init(); }
    { extern void proxy_init(void); proxy_init(); }
    { extern void cron_init(void); cron_init(); }
    {
        extern void zram_init(void);
        extern void *dma_alloc(size_t bytes, uint64_t *phys_out);
        extern void dma_free(void *virt, size_t bytes);
        zram_init();
        uint64_t dphys = 0;
        void *dvirt = dma_alloc(16384, &dphys);
        if (dvirt && dphys > 0 && dphys < 0x100000000ULL) {
            kprintf("[DMA] Coherent <4GiB DMA buffer verified at 0x%llx\n",
                    (unsigned long long)dphys);
            dma_free(dvirt, 16384);
        }
    }
    { extern void rcu_init(void); rcu_init(); }
    { extern void workqueue_init(void); workqueue_init(); }
    sdmmc_init();
    i2c_init();
    spi_init();
    gpio_init();
    {
        extern void driver_model_init(void);
        extern int smbus_init(void);
        extern void usb_msc_init(void);
        extern void optical_init(void);
        extern void touch_init(uint8_t dev_type, uint16_t max_x, uint16_t max_y);
        extern void gamepad_init(void);
        extern void edid_init(void);
        extern int gpu_vendor_probe(void);
        extern void gpu_sched_init(uint64_t aperture_base, uint64_t aperture_size);
        extern void backlight_init(uint32_t max_level);
        extern void wifi_init(void);
        extern void bt_init(void);
        extern void usb_audio_init(void);
        extern void uvc_init(void);
        extern void printer_init(void);
        extern void acpi_pm_init(void);
        extern void thermal_init(void);
        extern void biometric_sc_init(void);
        extern void lvm_init(void);
        extern void snapshot_init(void);
        extern void quota_init(void);
        extern void vpn_init(void);
        extern void gfx_ext_init(void);
        extern void tk_notif_init(void);
        extern void tk_assoc_init(void);
        extern void tk_a11y_init(void);
        extern void shell_ext_init(void);
        extern void media_srv_init(void);
        extern void prof_init(void);
        extern void im_init(void);
        extern void adv_platform_init(void);
        extern void boot_mgr_init(void);
        driver_model_init();
        smbus_init();
        usb_msc_init();
        optical_init();
        touch_init(1, 4096, 4096);
        gamepad_init();
        edid_init();
        gpu_vendor_probe();
        gpu_sched_init(0xD0000000ULL, 0x10000000ULL);
        backlight_init(1000);
        wifi_init();
        bt_init();
        usb_audio_init();
        uvc_init();
        printer_init();
        acpi_pm_init();
        thermal_init();
        biometric_sc_init();
        lvm_init();
        snapshot_init();
        quota_init();
        vpn_init();
        gfx_ext_init();
        tk_notif_init();
        tk_assoc_init();
        tk_a11y_init();
        shell_ext_init();
        media_srv_init();
        prof_init();
        im_init();
        adv_platform_init();
        boot_mgr_init();
    }

    fb_init();
    extern void camera_init(void);
    camera_init();
    virtio_gpu_init();
    screen_init(); // Re-initialize screen to pick up fbcon!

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
    if (!vfs_resolve_path("/tmp")) ramfs_create_dir(root, "tmp");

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

    f = ramfs_create_file(bin, "ktest");
    ramfs_write(f, 0, (uint32_t)(_binary_build_user_ktest_elf_end - _binary_build_user_ktest_elf_start), _binary_build_user_ktest_elf_start);

    kprintf("[VFS] Populated /sbin and /bin with system daemons and user programs\n");

    /* Spawn PID 1 (myinit) */
    kprintf("[PHASE4] Spawning PID 1 myinit...\n");
    process_create_user("myinit",
                        _binary_build_user_myinit_elf_start,
                        (uint64_t)(_binary_build_user_myinit_elf_end -
                                   _binary_build_user_myinit_elf_start));

#ifdef MYOS_SELFTEST
    kprintf("[SELFTEST] Launching forkdemo, dtest, stacktrip, ktest\n");
    run_user_program("forkdemo");
    run_user_program("dtest");
    run_user_program("stacktrip");
    run_user_program("ktest");
#endif

    /* Initialize embedded HTTP server document root and Server Mode registry
     * after VFS, storage, firewall, and network/DHCP are up. */
    {
        extern void httpd_init(void);
        extern void httpd_seed_www(void);
        extern void server_init(void);
        httpd_init();
        httpd_seed_www();
        server_init();
        {
            extern int dmcrypt_self_test(void);
            extern int fw_self_test(void);
            extern int usb_msc_self_test(void);
            extern int tls_self_test(void);
            kprintf("[DMCRYPT] self-test %s\n", dmcrypt_self_test() == 0 ? "OK" : "FAIL");
            kprintf("[FIREWALL] self-test %s\n", fw_self_test() == 0 ? "OK" : "FAIL");
            kprintf("[USB_MSC] BOT self-test %s\n", usb_msc_self_test() == 0 ? "OK" : "FAIL");
            kprintf("[TLS] record self-test %s\n", tls_self_test() == 0 ? "OK" : "FAIL");
            extern int boot_recovery_self_test(void);
            kprintf("[BOOT_RECOVERY] A/B rollback self-test %s\n",
                    boot_recovery_self_test() == 0 ? "OK" : "FAIL");
            extern int novafs_fsck(void);
            int fsck_rc = novafs_fsck();
            kprintf("[NOVAFS] fsck %s (rc=%d)\n", fsck_rc == 0 ? "OK" : "FAIL", fsck_rc);
            /* Ensure partitions on AHCI/NVMe/other whole disks are registered */
            {
                extern int blkdev_scan_partitions(block_device_t *disk);
                int bn = blkdev_count();
                for (int bi = 0; bi < bn; bi++) {
                    block_device_t *bd = blkdev_at(bi);
                    if (bd && bd->whole == NULL) (void)blkdev_scan_partitions(bd);
                }
            }
#ifdef MYOS_BLKDEV_TEST
            extern int blkdev_test_ro_protection(void);
            (void)blkdev_test_ro_protection();
#endif
        }
    }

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