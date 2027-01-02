#include "syscall.h"
#include "../include/blkdev.h"
#include "process.h"
#include "heap.h"
#include "pmm.h"
#include "timer.h"
#include "idt.h"
#include "mmap.h"
#include "shm.h"
#include "ipc.h"
#include "rlimit.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#include "../drivers/screen.h"
#include "../drivers/keyboard.h"
#include "../drivers/rtc.h"
#include "../drivers/serial.h"
#include "../fs/vfs.h"
#include "vtty.h"
#include "../include/c_gui.h"
#include "../gui/wm.h"
#include "../gui/desktop.h"
#include "../gui/login.h"
#include "../drivers/mouse.h"
#include "../gui/theme.h"
#include "../drivers/ac97.h"
#include "../drivers/driver.h"
#include "../drivers/pci.h"
#include "storage.h"
#include "acpi.h"
#include "power_net.h"
#include "../net/socket.h"
#include "pkg.h"
#include "archive.h"
extern int pkg_dpkg_list_to_buf(char *out_buf, size_t max_len);
extern int pkg_show_to_buf(const char *name, char *out_buf, size_t max_len);
extern int pkg_install_deb_file_to_buf(const char *filepath, char *out_buf, size_t max_len);
extern int pkg_remove_to_buf(const char *name, char *out_buf, size_t max_len);
#include "../fs/novafs.h"
#include <errno.h>

/* Forward declarations for file operation wrappers */
static int32_t sys_file_read_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6);
static int32_t sys_file_write_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6);
static int32_t sys_file_create_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                       uint64_t a4, uint64_t a5, uint64_t a6);
static int32_t sys_file_delete_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                       uint64_t a4, uint64_t a5, uint64_t a6);
static int32_t sys_file_list_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6);
static int32_t sys_file_info_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6);

extern char keyboard_getchar(void);

/* User pointer validation. With the kernel identity-mapped below 0x40000000
 * (kernel image, heap, PMM structures, MMIO) and a higher-half alias at
 * 0xFFFF800000000000, only the band between the two can be legitimate user
 * space (mmap region 0x40000000+, user stack near 0xBFFFF…). This replaces
 * the previous "src < 0xC0000000" test which wrongly admitted the heap.
 * NOTE: fault-tolerant copy-through on unmapped pages is Phase 3 (SMAP +
 * probing); this is the range gate only. */
#define USER_ADDR_MIN   0x40000000ULL
#define USER_ADDR_MAX   0xFFFF800000000000ULL

static int in_user_range(uintptr_t addr, size_t n) {
    if (n > 0 && (addr < USER_ADDR_MIN || addr >= USER_ADDR_MAX)) return 0;
    if (n == 0) return 1;
    uintptr_t end = addr + n;
    return end > addr && end <= USER_ADDR_MAX;
}

static int copy_from_user(void *dst, const void *src, size_t n) {
    if (!dst) return -1;
    if (!src && n) return -1;
    if (!in_user_range((uintptr_t)src, n)) return -1;
    if (n) {
        stac();
        memcpy(dst, src, n);
        clac();
    }
    return 0;
}
static int copy_to_user(void *dst, const void *src, size_t n) {
    if (!dst) return -1;
    if (!src && n) return -1;
    if (!in_user_range((uintptr_t)dst, n)) return -1;
    if (n) {
        stac();
        memcpy(dst, src, n);
        clac();
    }
    return 0;
}

/* Copy a NUL-terminated user string into a kernel buffer, stopping at the
 * terminator. Reads byte-at-a-time under stac so a string that ends near a
 * page boundary cannot fault the kernel by over-reading past the mapping. */
static int copy_str_from_user(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0) return -1;
    if ((uintptr_t)src < USER_ADDR_MIN || (uintptr_t)src >= USER_ADDR_MAX) return -1;
    size_t i = 0;
    stac();
    for (; i < dst_size - 1; i++) {
        /* Bound every byte, not just the first address: a string starting
         * near USER_ADDR_MAX must not read into the non-canonical/higher
         * half. */
        if ((uintptr_t)(src + i) >= USER_ADDR_MAX) { clac(); return -1; }
        char c = src[i];
        dst[i] = c;
        if (c == '\0') { clac(); return 0; }
    }
    clac();
    dst[dst_size - 1] = '\0';
    return -1;  /* no NUL within capacity */
}

typedef int32_t (*syscall_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

static int os_control_is_authenticated(void);

static syscall_fn syscall_table[NUM_SYSCALLS] = {0};
registers_t *g_current_regs;

/* --- Individual syscall implementations --- */

static int32_t sys_exit(uint64_t code, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6;
    process_exit((int)code);
    return 0;   /* Never reached */
}

static int32_t sys_fork(uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6; (void)a6;
    /* process_fork needs the caller's full syscall frame (to build the
     * child's resume state); it is captured by syscall_dispatch. */
    return process_fork(g_current_regs);
}

static int32_t sys_read(uint64_t fd, uint64_t buf_ptr, uint64_t count,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (fd >= MAX_OPEN_FILES || !proc->fd_table[fd].in_use)
        return -1;

    vfs_node_t *node = proc->fd_table[fd].node;
    if (!node) return -1;
    if (count == 0) return 0;
    if (!in_user_range(buf_ptr, count)) return -1;

    /* SHM fds carry shmid | 0x80000000 in ->node; serve them from the segment
     * instead of letting vfs_read() dereference the marker as a vfs_node_t. */
    uintptr_t node_tag = (uintptr_t)node;
    if (node_tag & 0x80000000) {
        int shmid = (int)(node_tag & 0x7FFFFFFF);
        shm_segment_t *segs = shm_get_segments();
        if (shmid < 0 || shmid >= SHM_MAX_SEGMENTS || !segs[shmid].in_use)
            return -1;
        uint64_t off = proc->fd_table[fd].offset;
        if (off >= segs[shmid].size) return 0;
        uint32_t n = (uint32_t)count;
        if (n > segs[shmid].size - off) n = (uint32_t)(segs[shmid].size - off);
        memcpy((void *)(uintptr_t)buf_ptr,
               (const void *)(uintptr_t)(segs[shmid].phys_addr + off), n);
        proc->fd_table[fd].offset += n;
        return (int32_t)n;
    }

    uint8_t bounce[256];
    uint32_t total = 0;

    /* Console read: pull from the process's virtual terminal. In a graphical
     * session the GUI feeds that terminal from the focused window's keyboard,
     * so the same code serves the serial console and a window with no syscall
     * differences. */
    if (node == vfs_resolve_path("/dev/console")) {
        vtty_t *v = proc->vtty ? proc->vtty : console_boot();
        while (total < count) {
            uint32_t n = (uint32_t)(count - total);
            if (n > sizeof(bounce)) n = sizeof(bounce);
            uint32_t got = 0;
            while (got < n) {
                char c;
                if (!v) {
                    /* No terminal bound: nothing can ever arrive, so yield
                     * rather than spin. */
                    process_sleep(1);
                    continue;
                }
                c = vtty_read_blocking(v);

                /* Canonical mode: convert carriage return to newline */
                if (c == '\r') {
                    c = '\n';
                }

                /* Canonical line editing: backspace / delete */
                if (c == '\b' || (uint8_t)c == 0x7F || c == 8) {
                    if (got > 0) {
                        got--;
                        vtty_putc(v, '\b');
                        vtty_putc(v, ' ');
                        vtty_putc(v, '\b');
                    }
                    continue;
                }

                /* Echo so the typed line appears in the terminal. */
                vtty_putc(v, c);
                bounce[got++] = (uint8_t)c;
                if (c == '\n') break;
            }
            if (copy_to_user((void *)(uintptr_t)(buf_ptr + total), bounce, got) != 0)
                return -1;
            total += got;
            if (got < n) break;
        }
        return (int32_t)total;
    }

    while (total < count) {
        uint32_t n = (uint32_t)(count - total);
        if (n > sizeof(bounce)) n = sizeof(bounce);
        int bytes = vfs_read(node, proc->fd_table[fd].offset + total, n, bounce);
        if (bytes < 0) return bytes;
        if (bytes == 0) break;
        if (copy_to_user((void *)(uintptr_t)(buf_ptr + total), bounce,
                         (size_t)bytes) != 0)
            return -1;
        total += (uint32_t)bytes;
        if ((uint32_t)bytes < n) break;
    }
    proc->fd_table[fd].offset += total;
    return (int32_t)total;
}

static int32_t sys_write(uint64_t fd, uint64_t buf_ptr, uint64_t count,
                         uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (fd >= MAX_OPEN_FILES || !proc->fd_table[fd].in_use)
        return -1;

    if (count == 0) return 0;
    if (!in_user_range(buf_ptr, count)) return -1;

    vfs_node_t *node = proc->fd_table[fd].node;
    int to_console = (node == vfs_resolve_path("/dev/console")) || fd == 1 || fd == 2;
    if (!to_console && !node) return -1;

    /* SHM fd: write into the segment's physical pages (identity-mapped). */
    uintptr_t node_tag = (uintptr_t)node;
    if (node_tag & 0x80000000) {
        if (to_console) return -1;
        int shmid = (int)(node_tag & 0x7FFFFFFF);
        shm_segment_t *segs = shm_get_segments();
        if (shmid < 0 || shmid >= SHM_MAX_SEGMENTS || !segs[shmid].in_use)
            return -1;
        uint64_t off = proc->fd_table[fd].offset;
        if (off >= segs[shmid].size) return 0;
        uint32_t n = (uint32_t)count;
        if (n > segs[shmid].size - off) n = (uint32_t)(segs[shmid].size - off);
        uint8_t bounce[256];
        uint32_t done = 0;
        while (done < n) {
            uint32_t chunk = n - done;
            if (chunk > sizeof(bounce)) chunk = sizeof(bounce);
            if (copy_from_user(bounce, (const void *)(uintptr_t)(buf_ptr + done), chunk) != 0)
                return -1;
            memcpy((void *)(uintptr_t)(segs[shmid].phys_addr + off + done), bounce, chunk);
            done += chunk;
        }
        proc->fd_table[fd].offset += done;
        return (int32_t)done;
    }

    /* Console output goes to the process's virtual terminal. The boot terminal
     * is mirrored to serial by the console writer, so a headless boot still
     * sees kernel log output while a windowed shell does not pollute it. */
    vtty_t *cv = proc->vtty ? proc->vtty : console_boot();
    vtty_t *boot = console_boot();
    bool is_boot_console = (cv == boot);

    uint8_t bounce[256];
    uint32_t total = 0;
    while (total < count) {
        uint32_t n = (uint32_t)(count - total);
        if (n > sizeof(bounce)) n = sizeof(bounce);
        if (copy_from_user(bounce, (const void *)(uintptr_t)(buf_ptr + total), n) != 0)
            return -1;
        if (to_console) {
            if (cv) {
                vtty_write(cv, (const char *)bounce, (int)n);
                /* Mirror boot console output to serial for headless debugging */
                if (is_boot_console) {
                    for (uint32_t i = 0; i < n; i++) serial_write(bounce[i]);
                }
            } else {
                for (uint32_t i = 0; i < n; i++) screen_putchar(bounce[i]);
                screen_sync_vga();
            }
            total += n;
            continue;
        }
        /* The fd offset already advances by `bytes` each iteration, so the chunk
         * address is just the current offset -- adding `total` as well skips
         * every second chunk (0, 512, 1024... instead of 0, 256, 512...). */
        int bytes = vfs_write(node, proc->fd_table[fd].offset, n, bounce);
        if (bytes < 0) return bytes;
        if (bytes == 0) break;
        proc->fd_table[fd].offset += bytes;
        total += (uint32_t)bytes;
        if ((uint32_t)bytes < n) break;
    }
    return (int32_t)total;
}

static int32_t sys_open(uint64_t path_ptr, uint64_t flags, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a6;
    process_t *proc = process_get_current();
    char path_buf[256];
    if (copy_str_from_user(path_buf, sizeof(path_buf),
                           (const char *)(uintptr_t)path_ptr) != 0) return -1;


    /* Step 1: Resolve full path */
    vfs_node_t *node = vfs_resolve_path(path_buf);
    if (!node) {
        if (!(flags & O_CREAT)) return -1;

        char *slash = strrchr(path_buf, '/');
        if (!slash || !slash[1]) return -1;

        vfs_node_t *parent;
        if (slash == path_buf) {
            parent = vfs_resolve_path("/");
        } else {
            *slash = '\0';
            parent = vfs_resolve_path(path_buf);
            *slash = '/';
        }

        int r = -1;
        if (parent && parent->create)
            r = parent->create(parent, slash + 1, S_DEF_FILE_MODE);
        if (r >= 0)
            node = vfs_resolve_path(path_buf);
        if (!node) {
            kprintf("[SYSCALL] create failed: %s r=%d\n", path_buf, r);
            return -1;
        }
    }

    /* Step 2: If O_CREAT, attempt to create missing file */
    

    int fd = process_alloc_fd(proc);
    if (fd < 0) return -1;

    proc->fd_table[fd].node = node;
    proc->fd_table[fd].offset = 0;
    proc->fd_table[fd].flags = flags;
    return fd;
}

static int32_t sys_close(uint64_t fd, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6;
    process_t *proc = process_get_current();
    process_free_fd(proc, (int)fd);
    return 0;
}

static int32_t sys_lseek(uint64_t fd, uint64_t offset, uint64_t whence,
                         uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (fd >= MAX_OPEN_FILES || !proc->fd_table[fd].in_use)
        return -1;

    vfs_node_t *node = proc->fd_table[fd].node;
    if (!node) return -1;

    /* Handle SEEK_SET, SEEK_CUR, SEEK_END */
    int64_t new_offset;
    switch (whence) {
        case 0: /* SEEK_SET */
            new_offset = (int64_t)offset;
            break;
        case 1: /* SEEK_CUR */
            new_offset = proc->fd_table[fd].offset + (int64_t)offset;
            break;
        case 2: /* SEEK_END */
            /* Use node->length for file size */
            new_offset = (int64_t)node->length + (int64_t)offset;
            break;
        default:
            return -1;
    }

    if (new_offset < 0) return -1;
    proc->fd_table[fd].offset = (uint64_t)new_offset;
    return (int32_t)new_offset;
}

static int32_t sys_getpid(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6; (void)a6;
    return process_get_current()->pid;
}

static int32_t sys_wait(uint64_t pid, uint64_t status_ptr, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a6;
    int status = 0;
    int ret = process_wait((pid_t)pid, status_ptr ? &status : NULL);
    if (ret > 0 && status_ptr) {
        if (copy_to_user((void *)(uintptr_t)status_ptr, &status, sizeof(status)) != 0)
            return -1;
    }
    return ret;
}

static int32_t sys_kill(uint64_t pid, uint64_t sig, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a6;
    return process_kill((pid_t)pid, (int)sig);
}

static int32_t sys_sleep(uint64_t ms, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6;
    process_sleep(ms);
    return 0;
}

static int32_t sys_yield(uint64_t a1, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6; (void)a6;
    process_yield();
    return 0;
}

static int32_t sys_time(uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6; (void)a6;
    return (int32_t)timer_get_seconds();
}

static int32_t sys_putchar(uint64_t c, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6;
    /* Must go to the same destination as sys_write. libc puts() emits the
     * string with write() and the trailing newline with putchar(), so sending
     * putchar() to the legacy VGA text console instead of the process's
     * virtual terminal splits one line across two devices: the text shows up
     * in the terminal window but its newlines vanish, so every line is
     * appended to the end of the previous one and multi-line output renders
     * as one long wrapped run. */
    process_t *proc = process_get_current();
    vtty_t *cv = proc ? (proc->vtty ? proc->vtty : console_boot()) : NULL;
    if (cv) {
        vtty_putc(cv, (char)c);
        /* Mirror the boot console to serial exactly like sys_write(): ring-3
         * programs that emit output one byte at a time (printf_simple) must
         * still be visible in a headless serial log. */
        if (cv == console_boot()) serial_write((char)c);
    } else {
        screen_putchar((char)c);
        screen_sync_vga();
    }
    return 0;
}

static int32_t sys_getchar(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6; (void)a6;
    char c = 0;
    while ((c = keyboard_getchar()) == 0) {
        process_sleep(1);
    }
    return c;
}

static int32_t sys_ps(uint64_t a1, uint64_t a2, uint64_t a3,
                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6; (void)a6;
    process_dump_all();
    return 0;
}

static int32_t sys_uptime(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6; (void)a6;
    return (int32_t)timer_get_seconds();
}

/* Memory report (same numbers as /proc/meminfo). The syscall existed in the
 * ABI table but was never wired to a handler, so the userspace `meminfo`
 * command always failed. */
static int32_t sys_meminfo(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    uint64_t total = pmm_get_total_pages();
    uint64_t free = pmm_get_free_pages();
    uint64_t used = (total > free) ? total - free : 0;
    size_t heap_used = 0, heap_free = 0;
    heap_stats(&heap_used, &heap_free);
    kprintf("[MEM] MemTotal=%u MiB MemFree=%u MiB MemUsed=%u MiB "
            "HeapUsed=%u KiB Processes=%u\n",
            (unsigned)(total * 4096ULL / (1024 * 1024)),
            (unsigned)(free * 4096ULL / (1024 * 1024)),
            (unsigned)(used * 4096ULL / (1024 * 1024)),
            (unsigned)(heap_used / 1024),
            (unsigned)process_count());
    return 0;
}

static int32_t sys_execve(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    char path_buf[256];
    if (copy_str_from_user(path_buf, sizeof(path_buf),
                           (const char *)(uintptr_t)a1) != 0) return -1;
    const char *path = path_buf;

    /* Copy argv from user space */
    int argc = 0;
    const char **argv = NULL;
    if (a2) {
        /* First count the arguments */
        const char **user_argv = (const char **)(uintptr_t)a2;
        const char *arg;
        while (1) {
            if (copy_from_user(&arg, &user_argv[argc], sizeof(arg)) != 0) break;
            if (!arg) break;
            argc++;
            if (argc > 64) break;  /* Sanity limit */
        }
        /* Allocate and copy argv array */
        argv = kmalloc_tagged((argc + 1) * sizeof(char *), HEAP_TAG_SYSCALL);
        if (argv) {
            for (int i = 0; i < argc; i++) {
                if (copy_from_user(&arg, &user_argv[i], sizeof(arg)) == 0 && arg) {
                    /* Bound the user string through a kernel buffer first:
                     * with SMAP on, strlen() on the raw user pointer faults. */
                    char argbuf[256];
                    if (copy_str_from_user(argbuf, sizeof(argbuf), arg) != 0) {
                        argv[i] = NULL;
                        continue;
                    }
                    size_t len = strlen(argbuf) + 1;
                    char *copy = kmalloc(len);
                    if (copy) {
                        memcpy(copy, argbuf, len);
                        argv[i] = copy;
                    } else {
                        argv[i] = NULL;
                    }
                } else {
                    argv[i] = NULL;
                }
            }
            argv[argc] = NULL;
        }
    }

    /* Copy envp from user space */
    int envc = 0;
    const char **envp = NULL;
    if (a3) {
        const char **user_envp = (const char **)(uintptr_t)a3;
        const char *env;
        while (1) {
            if (copy_from_user(&env, &user_envp[envc], sizeof(env)) != 0) break;
            if (!env) break;
            envc++;
            if (envc > 64) break;
        }
        envp = kmalloc((envc + 1) * sizeof(char *));
        if (envp) {
            for (int i = 0; i < envc; i++) {
                if (copy_from_user(&env, &user_envp[i], sizeof(env)) == 0 && env) {
                    char envbuf[256];
                    if (copy_str_from_user(envbuf, sizeof(envbuf), env) != 0) {
                        envp[i] = NULL;
                        continue;
                    }
                    size_t len = strlen(envbuf) + 1;
                    char *copy = kmalloc(len);
                    if (copy) {
                        memcpy(copy, envbuf, len);
                        envp[i] = copy;
                    } else {
                        envp[i] = NULL;
                    }
                } else {
                    envp[i] = NULL;
                }
            }
            envp[envc] = NULL;
        }
    }

    vfs_node_t *node = vfs_resolve_path(path);
    if (!node) {
        if (argv) { for (int i = 0; i < argc; i++) kfree((void *)argv[i]); kfree(argv); }
        if (envp) { for (int i = 0; i < envc; i++) kfree((void *)envp[i]); kfree(envp); }
        return -1;
    }
    uint32_t size = node->length;
    if (size == 0) {
        if (argv) { for (int i = 0; i < argc; i++) kfree((void *)argv[i]); kfree(argv); }
        if (envp) { for (int i = 0; i < envc; i++) kfree((void *)envp[i]); kfree(envp); }
        return -1;
    }
    uint8_t *data = (uint8_t *)kmalloc_tagged(size, HEAP_TAG_PROC);
    if (!data) {
        if (argv) { for (int i = 0; i < argc; i++) kfree((void *)argv[i]); kfree(argv); }
        if (envp) { for (int i = 0; i < envc; i++) kfree((void *)envp[i]); kfree(envp); }
        return -1;
    }
    int bytes = vfs_read(node, 0, size, data);
    if (bytes < 0 || (uint32_t)bytes != size) {
        kfree(data);
        if (argv) { for (int i = 0; i < argc; i++) kfree((void *)argv[i]); kfree(argv); }
        if (envp) { for (int i = 0; i < envc; i++) kfree((void *)envp[i]); kfree(envp); }
        return -1;
    }
    char name[PROCESS_NAME_LEN];
    const char *base = path;
    const char *p = path;
    while (*p) {
        if (*p == '/') base = p + 1;
        p++;
    }
    strncpy(name, base, PROCESS_NAME_LEN - 1);
    name[PROCESS_NAME_LEN - 1] = '\0';
    process_t *proc = process_create_user_with_args(name, data, size, argc, argv, envp);
    kfree(data);
    if (argv) { for (int i = 0; i < argc; i++) kfree((void *)argv[i]); kfree(argv); }
    if (envp) { for (int i = 0; i < envc; i++) kfree((void *)envp[i]); kfree(envp); }
    if (!proc) return -1;
    return proc->pid;
}

/* --- Credential Syscalls (178-186) --- */
static int32_t sys_getuid(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return (int32_t)process_getuid();
}

static int32_t sys_setuid(uint64_t uid, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return process_setuid((uint32_t)uid);
}

static int32_t sys_getgid(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return (int32_t)process_getgid();
}

static int32_t sys_setgid(uint64_t gid, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return process_setgid((uint32_t)gid);
}

static int32_t sys_geteuid(uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return (int32_t)process_geteuid();
}

static int32_t sys_getegid(uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return (int32_t)process_getegid();
}

static int32_t sys_elevate(uint64_t cred_ptr, uint64_t a2, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    /* Expect username:password format in cred_ptr */
    char cred[128];
    if (copy_str_from_user(cred, sizeof(cred), (const char *)(uintptr_t)cred_ptr) != 0)
        return -1;
    /* Split on ':' */
    char *sep = strchr(cred, ':');
    if (sep) {
        *sep = '\0';
        char *user = cred;
        char *pass = sep + 1;
        return process_elevate(user, pass);
    }
    return -1;
}

static int32_t sys_sandbox(uint64_t caps, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return process_sandbox_entry((uint32_t)caps);
}

static int32_t sys_perm_request(uint64_t app_ptr, uint64_t resource, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    char app[64];
    if (copy_str_from_user(app, sizeof(app), (const char *)(uintptr_t)app_ptr) != 0)
        return -1;
    return process_perm_request(app, (uint32_t)resource);
}

/* --- PATH/Filesystem Syscalls --- */
static int32_t sys_getcwd(uint64_t buf_ptr, uint64_t size, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;
    if (!buf_ptr || size == 0) return -EINVAL;
    if (!in_user_range(buf_ptr, size)) return -EFAULT;

    /* Get current working directory from process */
    const char *cwd = process_get_cwd(proc);
    if (!cwd) {
        cwd = "/";  /* Default to root */
    }

    size_t cwd_len = strlen(cwd);
    if (cwd_len >= size) return -ERANGE;

    const char *src = cwd;
    char *dst = (char *)(uintptr_t)buf_ptr;
    while (*src) {
        *dst++ = *src++;
    }
    *dst = '\0';

    return (int32_t)cwd_len;
}

/* Resolve a user-supplied path against the process cwd: relative paths (the
 * shell's bare names, e.g. "test" from /home) become absolute, because
 * vfs_resolve_path() only walks absolute paths. Returns 0, or -EINVAL when
 * the joined result would not fit. */
static int32_t resolve_user_path(const char *cwd, const char *in,
                                 char *out, uint32_t outsz) {
    if (in[0] == '/') {
        if (strlen(in) + 1 > outsz) return -EINVAL;
        strcpy(out, in);
        return 0;
    }
    if (!cwd || cwd[0] == '\0') cwd = "/";
    uint32_t clen = (uint32_t)strlen(cwd);
    uint32_t plen = (uint32_t)strlen(in);
    uint32_t sep = (cwd[clen - 1] == '/') ? 0 : 1;
    if (clen + sep + plen + 1 > outsz) return -EINVAL;
    memcpy(out, cwd, clen);
    uint32_t o = clen;
    if (sep) out[o++] = '/';
    memcpy(out + o, in, plen);
    out[o + plen] = '\0';
    return 0;
}

static int32_t sys_chdir(uint64_t path_ptr, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    char path_buf[256];
    if (copy_str_from_user(path_buf, sizeof(path_buf),
                           (const char *)(uintptr_t)path_ptr) != 0)
        return -EFAULT;

    /* Relative paths resolve against the process cwd. */
    char resolved[512];
    int32_t rr = resolve_user_path(process_get_cwd(proc), path_buf,
                                   resolved, sizeof(resolved));
    if (rr != 0) return rr;

    vfs_node_t *node = vfs_resolve_path(resolved);
    if (!node || !(node->flags & VFS_DIRECTORY))
        return -ENOENT;

    /* Update process cwd (store the absolute form). */
    process_set_cwd(proc, resolved);
    return 0;
}

static int32_t sys_mkdir(uint64_t path_ptr, uint64_t mode, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)mode; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    char path_buf[256];
    if (copy_str_from_user(path_buf, sizeof(path_buf),
                           (const char *)(uintptr_t)path_ptr) != 0)
        return -EFAULT;

    /* The shell passes bare names ("mkdir test" while cwd is /home). The old
     * code split on the last '/' and bailed with -EINVAL whenever the name
     * had no slash, so relative mkdir never reached the filesystem at all.
     * Join onto the cwd first; the result is always absolute. */
    char resolved[512];
    int32_t rr = resolve_user_path(process_get_cwd(proc), path_buf,
                                   resolved, sizeof(resolved));
    if (rr != 0) return rr;

    /* Find parent directory */
    char parent[512], name[64];
    int last_slash = -1;
    for (int i = 0; resolved[i]; i++) {
        if (resolved[i] == '/') last_slash = i;
    }
    if (last_slash < 0) return -EINVAL;
    if (last_slash == 0) {
        strcpy(parent, "/");
    } else {
        strncpy(parent, resolved, last_slash);
        parent[last_slash] = '\0';
    }
    strncpy(name, resolved + last_slash + 1, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    if (name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -EINVAL;

    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir || !(dir->flags & VFS_DIRECTORY)) return -ENOENT;

    /* Create directory */
    if (dir->mkdir) {
        return dir->mkdir(dir, name, S_DEF_DIR_MODE);
    }
    return -ENOSYS;
}

static int32_t sys_unlink(uint64_t path_ptr, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    char path_buf[256];
    if (copy_str_from_user(path_buf, sizeof(path_buf),
                           (const char *)(uintptr_t)path_ptr) != 0)
        return -EFAULT;

    /* Find parent directory */
    char parent[256], name[64];
    int last_slash = -1;
    for (int i = 0; path_buf[i]; i++) {
        if (path_buf[i] == '/') last_slash = i;
    }
    if (last_slash <= 0) return -EINVAL;

    strncpy(parent, path_buf, last_slash);
    parent[last_slash] = '\0';
    strncpy(name, path_buf + last_slash + 1, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';

    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir || !(dir->flags & VFS_DIRECTORY)) return -ENOENT;

    /* Delete file/directory */
    if (dir->unlink) {
        return dir->unlink(dir, name);
    }
    return -ENOSYS;
}

static int32_t sys_readdir(uint64_t fd, uint64_t index, uint64_t name_buf,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;
    if (fd >= MAX_OPEN_FILES || !proc->fd_table[fd].in_use)
        return -1;

    vfs_node_t *node = proc->fd_table[fd].node;
    if (!node || !(node->flags & VFS_DIRECTORY) || !node->readdir)
        return -ENOENT;

    if (!name_buf) return -EFAULT;

    /* Read directory entry at index */
    vfs_node_t *child = node->readdir(node, (uint32_t)index);
    if (!child) return 0;  /* End of directory */

    /* Copy name to user space */
    size_t name_len = strlen(child->name);
    if (name_len == 0) {
        return -1;
    }

    /* Copy the filename */
    size_t to_copy = name_len;
    if (to_copy > 255) to_copy = 255;

    if (copy_to_user((void *)(uintptr_t)name_buf, child->name, to_copy + 1) != 0)
        return -EFAULT;

    return (int32_t)to_copy;
}

static int32_t sys_power_reboot(uint64_t a1, uint64_t a2, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    /* Trigger system reboot */
    acpi_reboot();
    return 0;
}

static int32_t sys_power_shutdown(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    /* Trigger system shutdown */
    acpi_shutdown();
    return 0;
}

static int32_t sys_socket_shutdown_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return shutdown((int)a1, (int)a2);
}

/* --- mmap/munmap/mprotect Syscalls --- */

static int32_t syscall_mmap(uint64_t addr, uint64_t length, uint64_t prot,
                            uint64_t flags, uint64_t fd, uint64_t offset) {
    process_t *proc = process_get_current();
    if (!proc) return (int32_t)(uintptr_t)MAP_FAILED;
    /* D9: RLIMIT_MEMORY gates address-space growth (0 = unlimited). */
    if (!rlimit_memory_allowed(proc, length))
        return (int32_t)(uintptr_t)MAP_FAILED;
    void *ret = sys_mmap(proc, addr, length, prot, flags, (int)fd, offset);
    return (int32_t)(uintptr_t)ret;
}

static int32_t syscall_munmap(uint64_t addr, uint64_t length, uint64_t a3,
                              uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;
    return sys_munmap(proc, addr, length);
}

static int32_t syscall_mprotect(uint64_t addr, uint64_t length, uint64_t prot,
                                uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;
    return sys_mprotect(proc, addr, length, (uint32_t)prot);
}

/* --- Shared Memory Syscalls --- */

extern int shm_create(const char *name, uint64_t size);
extern int shm_open(const char *name);
extern void *shm_attach(int shmid);
extern int shm_detach(int shmid, void *addr);
extern int shm_destroy(int shmid);

static int32_t sys_shmget(uint64_t name_ptr, uint64_t size, uint64_t flags,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)flags; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;
    
    char name[SHM_NAME_MAX];
    if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)name_ptr) != 0)
        return -1;
    
    /* Create or open shared memory segment */
    int shmid = shm_create(name, size);
    if (shmid < 0) {
        /* Try to open existing */
        shmid = shm_open(name);
        if (shmid < 0) return -1;
    }
    
    /* Return a special fd for shm (using high bit to mark as shm) */
    int fd = process_alloc_fd(proc);
    if (fd < 0) return -1;
    
    /* Store shmid in fd table (using node pointer as shmid marker) */
    proc->fd_table[fd].in_use = 1;
    proc->fd_table[fd].node = (vfs_node_t *)(uintptr_t)(shmid | 0x80000000);
    proc->fd_table[fd].offset = 0;
    proc->fd_table[fd].flags = 0;
    
    return fd;
}

static int32_t sys_shmctl(uint64_t fd, uint64_t cmd, uint64_t arg,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;
    if (fd >= MAX_OPEN_FILES || !proc->fd_table[fd].in_use) return -1;
    
    /* Check if it's an shm fd */
    uintptr_t node_ptr = (uintptr_t)proc->fd_table[fd].node;
    if (!(node_ptr & 0x80000000)) return -1;
    int shmid = node_ptr & 0x7FFFFFFF;
    
    switch ((int)cmd) {
        case 0: /* SHM_ATTACH - map into address space via mmap */
            return shmid;
        case 1: /* SHM_DETACH */
            return shm_detach(shmid, (void *)(uintptr_t)arg);
        case 2: /* SHM_DESTROY */
            process_free_fd(proc, (int)fd);
            return shm_destroy(shmid);
        default:
            return -1;
    }
}

/* --- GUI Syscalls (Phase 3: Go Shell -> GUI engine) --- */

extern void *c_gui_create_surface(int width, int height);
extern int c_gui_blit_surface(void *surface, int x, int y);
extern void c_gui_invalidate_window(uint64_t id, int32_t x, int32_t y, int32_t w, int32_t h);
extern void c_gui_get_fb_info(int *width, int *height, int *pitch);

/* --- MYDP Syscalls (Phase 5) --- */
extern void c_gui_destroy_window(uint64_t id);

/* Surface handle registry - opaque handles instead of raw pointers */
#define MAX_SURFACES 64
static void *surface_registry[MAX_SURFACES];
static process_t *surface_owner[MAX_SURFACES];

static void *surface_lookup(uint64_t handle) {
    if (handle == 0 || handle >= MAX_SURFACES) return NULL;
    /* Handles are per-process: without the owner check any process could
     * blit/invalidate surfaces owned by another (cross-process GUI
     * interference / potential type confusion with window ids). */
    if (surface_owner[handle] != process_get_current()) return NULL;
    return surface_registry[handle];
}

static uint64_t surface_register(void *surf) {
    if (!surf) return 0;
    process_t *owner = process_get_current();
    for (uint64_t i = 1; i < MAX_SURFACES; i++) {
        if (surface_registry[i] == NULL) {
            surface_registry[i] = surf;
            surface_owner[i] = owner;
            return i;
        }
    }
    return 0;  /* Registry full */
}

static int32_t sys_gui_create_surface(uint64_t w, uint64_t h, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    void *surf = c_gui_create_surface((int)w, (int)h);
    uint64_t handle = surface_register(surf);
    return (int32_t)handle;
}

static int32_t sys_gui_blit_surface(uint64_t surf_handle, uint64_t x, uint64_t y,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    void *surf = surface_lookup(surf_handle);
    if (!surf) return -1;
    return c_gui_blit_surface(surf, (int)x, (int)y);
}

static int32_t sys_gui_invalidate(uint64_t id, uint64_t x, uint64_t y,
                                  uint64_t w, uint64_t h, uint64_t a6) {
    (void)a6;
    c_gui_invalidate_window(id, (int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
    return 0;
}

static int32_t sys_gui_get_fb_info(uint64_t w_ptr, uint64_t h_ptr, uint64_t p_ptr,
                                   uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    int width, height, pitch;
    c_gui_get_fb_info(&width, &height, &pitch);

    if (copy_to_user((void *)(uintptr_t)w_ptr, &width, sizeof(width)) != 0) return -1;
    if (copy_to_user((void *)(uintptr_t)h_ptr, &height, sizeof(height)) != 0) return -1;
    if (copy_to_user((void *)(uintptr_t)p_ptr, &pitch, sizeof(pitch)) != 0) return -1;
    return 0;
}

/* --- Extended GUI Syscalls for Java/GraalVM (Phase 4) --- */

static int32_t sys_gui_init(uint64_t width, uint64_t height, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return c_gui_init((uint32_t)width, (uint32_t)height);
}

static int32_t sys_gui_create_window(uint64_t title_ptr, uint64_t x, uint64_t y,
                                     uint64_t w, uint64_t h, uint64_t a6) {
    (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return 0;

    char title_buf[64];
    if (copy_str_from_user(title_buf, sizeof(title_buf),
                           (const char *)(uintptr_t)title_ptr) != 0) {
        return 0;
    }

    window_id_t id = c_gui_create_window(title_buf, (int32_t)x, (int32_t)y,
                                            (int32_t)w, (int32_t)h);
    return (int32_t)id;
}

static int32_t sys_gui_destroy_window(uint64_t id, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    /* Same gate as OS_CMD_WM_CLOSE: destroying windows is a privileged op. */
    if (!os_control_is_authenticated()) return -EPERM;
    c_gui_destroy_window((window_id_t)id);
    return 0;
}

static int32_t sys_gui_render_frame(uint64_t a1, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return c_gui_render_frame();
}

static int32_t sys_gui_set_framebuffer(uint64_t fb, uint64_t width, uint64_t height,
                                       uint64_t pitch, uint64_t a5, uint64_t a6) {
    (void)a5; (void)a6;
    /* SECURITY: Validate framebuffer pointer is in user space range
     * This prevents arbitrary kernel memory write primitives. Reject
     * absurd dimensions and check the byte count for overflow. */
    if (width > (1u << 20) || height > (1u << 20) || pitch > (1u << 24) ||
        (height != 0 && pitch > UINT64_MAX / height))
        return -1;
    uint64_t fb_bytes = pitch * height;
    if (fb_bytes == 0 || !in_user_range(fb, (size_t)fb_bytes)) {
        return -1;
    }
    c_gui_set_framebuffer((uint32_t *)(uintptr_t)fb, (uint32_t)width,
                             (uint32_t)height, (uint32_t)pitch);
    return 0;
}

static int32_t sys_gui_window_count(uint64_t a1, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return c_gui_window_count();
}

/* sys_gui_get_window REMOVED - violated FFI.md invariant 4 (returned raw kernel pointer)
 * No kernel callers existed. Use sys_gui_get_window_rect for window properties instead. */

static int32_t sys_gui_push_key_event(uint64_t event_type, uint64_t scancode,
                                      uint64_t ascii, uint64_t modifiers,
                                      uint64_t a5, uint64_t a6) {
    (void)a5; (void)a6;
    c_gui_push_key_event((uint8_t)event_type, (uint8_t)scancode,
                            (uint8_t)ascii, (uint32_t)modifiers);
    return 0;
}

static int32_t sys_gui_push_mouse_event(uint64_t event_type, uint64_t x,
                                        uint64_t y, uint64_t button,
                                        uint64_t delta, uint64_t a6) {
    (void)a6;
    c_gui_push_mouse_event((uint8_t)event_type, (int32_t)x, (int32_t)y,
                              (uint8_t)button, (int32_t)delta);
    return 0;
}

static int32_t sys_gui_focus_window(uint64_t id, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return c_gui_focus_window((window_id_t)id);
}

static int32_t sys_gui_set_window_title(uint64_t id, uint64_t title_ptr,
                                        uint64_t a3, uint64_t a4,
                                        uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    char title_buf[64];
    if (copy_str_from_user(title_buf, sizeof(title_buf),
                           (const char *)(uintptr_t)title_ptr) != 0) {
        return -1;
    }

    return c_gui_set_window_title((window_id_t)id, title_buf);
}

static int32_t sys_gui_get_window_rect(uint64_t id, uint64_t rect_ptr,
                                       uint64_t a3, uint64_t a4,
                                       uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    rect_t rect;
    int result = c_gui_get_window_rect((window_id_t)id, &rect);
    if (result <= 0) return result;

    if (copy_to_user((void *)(uintptr_t)rect_ptr, &rect, sizeof(rect)) != 0)
        return -1;
    return 1;
}

static int32_t sys_gui_set_window_rect(uint64_t id, uint64_t rect_ptr,
                                       uint64_t a3, uint64_t a4,
                                       uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    rect_t rect;
    if (copy_from_user(&rect, (const void *)(uintptr_t)rect_ptr, sizeof(rect)) != 0)
        return -1;

    return c_gui_set_window_rect((window_id_t)id, &rect);
}

/* --- IPC/MYDP Syscalls for Cross-Language Integration --- */
/* All IPC functions are declared in ipc.h, no need to redeclare */

static int32_t sys_ipc_port_create(uint64_t name_ptr, uint64_t a2, uint64_t a3,
                                   uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    char name[64];
    if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)name_ptr) != 0)
        return -1;

    return ipc_port_create(name);
}

static int32_t sys_ipc_port_destroy(uint64_t port_id, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return ipc_port_destroy((int)port_id);
}

static int32_t sys_ipc_port_send(uint64_t port_id, uint64_t msg_ptr, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    /* Copy message from user space */
    ipc_msg_t msg;
    if (copy_from_user(&msg, (const void *)(uintptr_t)msg_ptr, sizeof(ipc_msg_t)) != 0)
        return -1;

    return ipc_port_send((int)port_id, &msg);
}

static int32_t sys_ipc_port_recv(uint64_t port_id, uint64_t msg_ptr, uint64_t block,
                                 uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    ipc_msg_t msg;
    int ret = ipc_port_recv((int)port_id, &msg, (bool)block);
    if (ret < 0) return ret;

    if (copy_to_user((void *)(uintptr_t)msg_ptr, &msg, sizeof(ipc_msg_t)) != 0)
        return -1;
    return 0;
}

static int32_t sys_ipc_port_find(uint64_t name_ptr, uint64_t a2, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    char name[64];
    if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)name_ptr) != 0)
        return -1;

    return ipc_port_find(name);
}

static int32_t sys_ipc_cap_grant(uint64_t target_pid, uint64_t port_id, uint64_t rights,
                                 uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return ipc_cap_grant((pid_t)target_pid, (uint32_t)port_id, (uint32_t)rights);
}

static int32_t sys_ipc_cap_revoke(uint64_t target_pid, uint64_t port_id, uint64_t a3,
                                  uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return ipc_cap_revoke((pid_t)target_pid, (uint32_t)port_id);
}

static int32_t sys_ipc_shm_create(uint64_t name_ptr, uint64_t size, uint64_t shmid_ptr,
                                  uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    char name[64];
    if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)name_ptr) != 0)
        return -1;

    uint32_t shmid;
    int ret = ipc_shm_create(name, (uint32_t)size, &shmid);
    if (ret >= 0) {
        if (copy_to_user((void *)(uintptr_t)shmid_ptr, &shmid, sizeof(shmid)) != 0)
            return -1;
    }
    return ret;
}

static int32_t sys_ipc_shm_attach(uint64_t shmid, uint64_t addr_ptr, uint64_t a3,
                                  uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    void *addr;
    int ret = ipc_shm_attach((int)shmid, &addr);
    if (ret >= 0) {
        if (copy_to_user((void *)(uintptr_t)addr_ptr, &addr, sizeof(addr)) != 0)
            return -1;
    }
    return ret;
}

static int32_t sys_ipc_shm_detach(uint64_t shmid, uint64_t addr, uint64_t a3,
                                  uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return ipc_shm_detach((int)shmid, (void *)(uintptr_t)addr);
}

static int32_t sys_ipc_shm_destroy(uint64_t shmid, uint64_t a2, uint64_t a3,
                                   uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return ipc_shm_destroy((int)shmid);
}

static int32_t sys_ipc_event_subscribe(uint64_t event_type, uint64_t handler_ptr,
                                       uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)event_type; (void)handler_ptr; (void)a3; (void)a4; (void)a5; (void)a6;
    /* Event subscription from userspace not directly supported for security */
    return -ENOSYS;
}

static int32_t sys_ipc_event_publish(uint64_t event_type, uint64_t msg_ptr,
                                     uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    ipc_msg_t msg;
    if (copy_from_user(&msg, (const void *)(uintptr_t)msg_ptr, sizeof(ipc_msg_t)) != 0)
        return -1;

    return ipc_event_publish((uint32_t)event_type, &msg);
}

/* --- MYDP Protocol Syscalls --- */

static int32_t sys_mydp_create_surface(uint64_t width, uint64_t height, uint64_t surface_ptr,
                                       uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    extern void *c_gui_create_surface(int width, int height);
    void *surface = c_gui_create_surface((int)width, (int)height);
    if (!surface) return -1;
    /* Return an opaque registry handle, never the raw kernel heap pointer
     * (docs/FFI.md invariant 4). */
    uint64_t handle = surface_register(surface);
    if (handle == 0) return -1;
    if (copy_to_user((void *)(uintptr_t)surface_ptr, &handle, sizeof(handle)) != 0)
        return -1;
    return 0;
}

static int32_t sys_mydp_attach_buffer(uint64_t surface_id, uint64_t buffer_id, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)surface_id; (void)buffer_id; (void)a3; (void)a4; (void)a5; (void)a6;
    /* Map shared memory buffer to surface */
    return 0;  /* Not fully implemented yet */
}

static int32_t sys_mydp_commit(uint64_t surface_id, uint64_t a2, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    /* Commit surface damage - invalidate full window */
    c_gui_invalidate_window(surface_id, 0, 0, 0, 0);
    return 0;
}

static int32_t sys_mydp_damage(uint64_t surface_id, uint64_t x, uint64_t y,
                               uint64_t w, uint64_t h, uint64_t a6) {
    (void)a6;
    c_gui_invalidate_window(surface_id, (int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
    return 0;
}

static int32_t sys_mydp_close_surface(uint64_t surface_id, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    c_gui_destroy_window(surface_id);
    return 0;
}

static int32_t sys_mydp_get_fb_info(uint64_t width_ptr, uint64_t height_ptr, uint64_t pitch_ptr,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    int width, height, pitch;
    extern void c_gui_get_fb_info(int *width, int *height, int *pitch);
    c_gui_get_fb_info(&width, &height, &pitch);

    if (copy_to_user((void *)(uintptr_t)width_ptr, &width, sizeof(width)) != 0) return -1;
    if (copy_to_user((void *)(uintptr_t)height_ptr, &height, sizeof(height)) != 0) return -1;
    if (copy_to_user((void *)(uintptr_t)pitch_ptr, &pitch, sizeof(pitch)) != 0) return -1;
    return 0;
}

/* --- Signal Handling Syscalls --- */

extern int sys_sigaction(int signum, const struct sigaction *act, struct sigaction *oldact);
extern int sys_sigprocmask(int how, const uint32_t *set, uint32_t *oldset);
extern int sys_sigreturn(registers_t *saved_regs);

static int32_t sys_sigaction_wrapper(uint64_t signum, uint64_t act_ptr, uint64_t oldact_ptr,
                                     uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    struct sigaction kact, kold;
    const struct sigaction *act = NULL;
    struct sigaction *oldact = NULL;
    if (act_ptr) {
        if (copy_from_user(&kact, (const void *)(uintptr_t)act_ptr, sizeof(kact)) != 0)
            return -EFAULT;
        act = &kact;
    }
    if (oldact_ptr) {
        if (!in_user_range(oldact_ptr, sizeof(kold))) return -EFAULT;
        oldact = &kold;
    }
    int ret = sys_sigaction((int)signum, act, oldact);
    if (ret == 0 && oldact_ptr) {
        if (copy_to_user((void *)(uintptr_t)oldact_ptr, &kold, sizeof(kold)) != 0)
            return -EFAULT;
    }
    return ret;
}

static int32_t sys_sigprocmask_wrapper(uint64_t how, uint64_t set_ptr, uint64_t oldset_ptr,
                                       uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    uint32_t kset = 0, kold = 0;
    const uint32_t *set = NULL;
    uint32_t *oldset = NULL;
    if (set_ptr) {
        if (copy_from_user(&kset, (const void *)(uintptr_t)set_ptr, sizeof(kset)) != 0)
            return -EFAULT;
        set = &kset;
    }
    if (oldset_ptr) {
        if (!in_user_range(oldset_ptr, sizeof(kold))) return -EFAULT;
        oldset = &kold;
    }
    int ret = sys_sigprocmask((int)how, set, oldset);
    if (ret == 0 && oldset_ptr) {
        if (copy_to_user((void *)(uintptr_t)oldset_ptr, &kold, sizeof(kold)) != 0)
            return -EFAULT;
    }
    return ret;
}

static int32_t sys_sigreturn_wrapper(uint64_t saved_regs_ptr, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (!in_user_range(saved_regs_ptr, sizeof(registers_t))) return -EFAULT;
    return sys_sigreturn((registers_t *)(uintptr_t)saved_regs_ptr);
}

/* --- OS Control Syscall --- */
/* Commands that mutate system state (accounts, packages, windows, storage)
 * require an authenticated session. OS_CMD_AUTH_LOGIN stays open — it is the
 * way to become authenticated — as do read-only queries. */
static int os_control_is_authenticated(void) {
    extern const char *auth_get_current_user(void);
    extern bool login_is_locked(void);
    const char *u = auth_get_current_user();
    /* Require both a signed-in user and an unlocked session: the lock
     * screen must not leave a usable credential behind. */
    return u && u[0] != '\0' && !login_is_locked();
}

static int os_control_needs_auth(int cmd) {
    switch (cmd) {
        case OS_CMD_AUTH_ADD_USER:
        case OS_CMD_AUTH_PASSWD:
        case OS_CMD_AUTH_LOGOUT:
        case OS_CMD_WM_CLOSE:
        case OS_CMD_PKG_INSTALL:
        case OS_CMD_PKG_REMOVE:
        case OS_CMD_PKG_UPDATE:
        case OS_CMD_PKG_INSTALL_FILE:
        case OS_CMD_NOVAFS_FSCK:
        case OS_CMD_STORAGE_SYNC:
            return 1;
        default:
            return 0;
    }
}

/* Append src to dst (capacity dst_cap) without ever overflowing; returns the
 * number of bytes that would have been appended (snprintf-style). */
static size_t os_cat(char *dst, size_t dst_cap, const char *src) {
    size_t used = strlen(dst);
    if (used >= dst_cap) return 0;
    size_t room = dst_cap - used - 1;
    size_t n = strlen(src);
    if (n > room) n = room;
    memcpy(dst + used, src, n);
    dst[used + n] = '\0';
    return n;
}

static int32_t sys_os_control(uint64_t cmd, uint64_t a1, uint64_t a2, uint64_t a3,
                              uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    if (os_control_needs_auth((int)cmd) && !os_control_is_authenticated())
        return -EPERM;
    switch ((int)cmd) {
        case OS_CMD_AUTH_LOGIN: {
            char u[32], p[32];
            if (copy_str_from_user(u, sizeof(u), (const char *)(uintptr_t)a1) != 0) return -1;
            if (copy_str_from_user(p, sizeof(p), (const char *)(uintptr_t)a2) != 0) return -1;
            if (auth_validate(u, p)) {
                auth_set_current_user(u);
                login_unlock();
                return 0;
            }
            return -1;
        }
        case OS_CMD_AUTH_ADD_USER: {
            char u[32], p[32];
            if (copy_str_from_user(u, sizeof(u), (const char *)(uintptr_t)a1) != 0) return -1;
            if (copy_str_from_user(p, sizeof(p), (const char *)(uintptr_t)a2) != 0) return -1;
            return auth_add_user(u, p) ? 0 : -1;
        }
        case OS_CMD_AUTH_PASSWD: {
            char u[32], p[32];
            if (copy_str_from_user(u, sizeof(u), (const char *)(uintptr_t)a1) != 0) return -1;
            if (copy_str_from_user(p, sizeof(p), (const char *)(uintptr_t)a2) != 0) return -1;
            return auth_change_password(u, p) ? 0 : -1;
        }
        case OS_CMD_AUTH_WHOAMI: {
            extern const char *auth_get_current_user(void);
            const char *cur = auth_get_current_user();
            if (!cur) cur = "myos";
            if (copy_to_user((void *)(uintptr_t)a1, cur, strlen(cur) + 1) != 0) return -1;
            return 0;
        }
        case OS_CMD_AUTH_USERS: {
            extern int auth_get_users(char names[][32], int max_users);
            char names[16][32];
            int cnt = auth_get_users(names, 16);
            char out[512] = "";
            for (int i = 0; i < cnt; i++) {
                os_cat(out, sizeof(out), names[i]);
                if (i < cnt - 1) os_cat(out, sizeof(out), " ");
            }
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            return cnt;
        }
        case OS_CMD_AUTH_LOCK:
        case OS_CMD_AUTH_LOGOUT: {
            login_lock();
            return 0;
        }
        case OS_CMD_WM_LIST: {
            int n = wm_window_count();
            char out[512] = "";
            for (int i = 0; i < n; i++) {
                wm_window_t *w = wm_window_by_creation(i);
                if (w) {
                    char item[80];
                    snprintf(item, sizeof(item), "[%d] %s%s\n", (int)w->id, w->title, w->focused ? " *" : "");
                    os_cat(out, sizeof(out), item);
                }
            }
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            return n;
        }
        case OS_CMD_WM_CLOSE: {
            char title[64];
            if (copy_str_from_user(title, sizeof(title), (const char *)(uintptr_t)a1) != 0) return -1;
            wm_window_t *w = wm_find(title);
            if (w) {
                wm_destroy(w);
                return 0;
            }
            return -1;
        }
        case OS_CMD_WM_FOCUS: {
            char title[64];
            if (copy_str_from_user(title, sizeof(title), (const char *)(uintptr_t)a1) != 0) return -1;
            wm_window_t *w = wm_find(title);
            if (w) {
                wm_focus(w);
                return 0;
            }
            return -1;
        }
        case OS_CMD_WM_TILE: {
            wm_tile_all();
            return 0;
        }
        case OS_CMD_APP_LAUNCH: {
            char name[32];
            if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)a1) != 0) return -1;
            if (desktop_launch(name)) return 0;
            return -1;
        }
        case OS_CMD_SET_THEME: {
            char name[32];
            if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)a1) != 0) return -1;
            desktop_set_theme(name);
            return 0;
        }
        case OS_CMD_SET_MOUSE: {
            mouse_set_sensitivity((uint8_t)a1);
            return 0;
        }
        case OS_CMD_GET_MOUSE: {
            return (int32_t)mouse_get_sensitivity();
        }
        case OS_CMD_SET_DPI: {
            theme_set_dpi((int)a1);
            desktop_invalidate();
            return 0;
        }
        case OS_CMD_GET_DPI: {
            return theme_get_dpi();
        }
        case OS_CMD_PLAY_SOUND: {
            sound_play_tone((uint32_t)a1, (uint32_t)a2);
            return 0;
        }
        case OS_CMD_STORAGE_INFO: {
            storage_device_info_t devs[4];
            int n = storage_get_devices(devs, 4);
            char out[512] = "";
            for (int i = 0; i < n; i++) {
                char line[128];
                snprintf(line, sizeof(line), "%s on %s (%s, %u MB free)\n",
                         devs[i].device_name, devs[i].mount_point, devs[i].fs_type,
                         (uint32_t)(devs[i].free_bytes / (1024 * 1024)));
                os_cat(out, sizeof(out), line);
            }
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            return n;
        }
        case OS_CMD_STORAGE_SYNC: {
            storage_save_users();
            return 0;
        }
        case OS_CMD_PORTABLE_LIST: {
            storage_device_info_t devs[4];
            int n = storage_get_devices(devs, 4);
            char out[512] = "";
            for (int i = 0; i < n; i++) {
                if (devs[i].is_portable) {
                    char line[128];
                    snprintf(line, sizeof(line), "PORTABLE: %s [%s] -> %s (%u MB)\n",
                             devs[i].device_name, devs[i].fs_type, devs[i].mount_point,
                             (uint32_t)(devs[i].total_bytes / (1024 * 1024)));
                    os_cat(out, sizeof(out), line);
                }
            }
            if (out[0] == '\0') strcpy(out, "No portable devices attached.\n");
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            return 0;
        }
        case OS_CMD_DRIVER_LIST: {
            int n = driver_count();
            if (!a1 || a2 == 0) return n;
            size_t cap = (a2 < 4096) ? (size_t)a2 : 4096;
            char *out = (char *)kmalloc(cap);
            if (!out) return -1;
            out[0] = '\0';
            for (int i = 0; i < n; i++) {
                const myos_driver_info_t *d = driver_get(i);
                if (d) {
                    char line[128];
                    snprintf(line, sizeof(line), "%s (%s, %s): %s\n",
                             d->name, d->category, d->status, d->description);
                    os_cat(out, cap, line);
                }
            }
            size_t len = strlen(out) + 1;
            if (len > cap) len = cap;
            out[len - 1] = '\0';
            int cp = copy_to_user((void *)(uintptr_t)a1, out, len);
            kfree(out);
            if (cp != 0) return -1;
            return n;
        }
        case OS_CMD_PCI_LIST: {
            int n = pci_device_count();
            char out[1024] = "";
            for (int i = 0; i < n; i++) {
                const pci_device_t *d = pci_get_device(i);
                if (d) {
                    char line[128];
                    snprintf(line, sizeof(line), "PCI %02x:%02x.%x  %04x:%04x  Class %02x:%02x  BAR0=0x%08x\n",
                             d->loc.bus, d->loc.slot, d->loc.func,
                             d->vendor, d->device, d->class_code, d->subclass, (uint32_t)d->bars[0]);
                    os_cat(out, sizeof(out), line);
                }
            }
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            return n;
        }
        case OS_CMD_POWER_STATUS: {
            power_state_t p;
            power_get_state(&p);
            bool has_battery = (p.battery_percent > 0 || p.voltage_mv > 0);
            if (a1 && a2 > 0) {
                char out[256];
                if (has_battery) {
                    snprintf(out, sizeof(out), "Power: %s | Battery: %u%% | Voltage: %u mV\nStatus: %s\nStandby: %s\n",
                             p.is_charging ? "AC Online (Charging)" : "Battery (Discharging)",
                             p.battery_percent, p.voltage_mv, p.status_str,
                             p.is_standby ? "Active" : "Normal");
                } else {
                    snprintf(out, sizeof(out), "Power: AC Only (No Battery Hardware)\nStatus: %s\nStandby: %s\n",
                             p.status_str,
                             p.is_standby ? "Active" : "Normal");
                }
                if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            }
            return has_battery ? (long)p.battery_percent : 0;
        }
        case OS_CMD_POWER_STANDBY: {
            if (a1 == 1) power_set_standby(true);
            else if (a1 == 0) power_set_standby(false);
            else power_toggle_standby();
            power_state_t p;
            power_get_state(&p);
            return p.is_standby ? 1 : 0;
        }
        case OS_CMD_POWER_CHARGING: {
            if (a1 == 1) power_set_charging(true);
            else if (a1 == 0) power_set_charging(false);
            else power_toggle_charging();
            power_state_t p;
            power_get_state(&p);
            return p.is_charging ? 1 : 0;
        }
        case OS_CMD_NET_STATUS: {
            net_state_t n;
            net_get_state(&n);
            if (a1 && a2 > 0) {
                char out[384];
                snprintf(out, sizeof(out),
                         "Ethernet (eth0): %s | %s | IP: %s\n"
                         "Wi-Fi    (wlan0): %s | SSID: %s | Signal: %d%% (%d dBm)\n"
                         "Bluetooth (bt0): %s | Device: %s (%d paired)\n",
                         n.eth_connected ? "Connected" : "Disconnected", n.eth_speed, n.eth_ip,
                         n.wifi_enabled ? (n.wifi_connected ? "Connected" : "Scanning") : "Disabled",
                         n.wifi_ssid, n.wifi_signal_pct, n.wifi_dbm,
                         n.bt_enabled ? "Enabled" : "Disabled", n.bt_device, n.bt_paired_count);
                if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            }
            return 0;
        }
        case OS_CMD_NET_WIFI: {
            net_toggle_wifi();
            net_state_t n;
            net_get_state(&n);
            return n.wifi_enabled ? 1 : 0;
        }
        case OS_CMD_NET_BT: {
            net_toggle_bt();
            net_state_t n;
            net_get_state(&n);
            return n.bt_enabled ? 1 : 0;
        }
        case OS_CMD_NET_ETH: {
            net_toggle_eth();
            net_state_t n;
            net_get_state(&n);
            return n.eth_connected ? 1 : 0;
        }
        case OS_CMD_GET_TIME: {
            datetime_t dt;
            rtc_get_time(&dt);
            if (a1 && a2 > 0) {
                char out[64];
                snprintf(out, sizeof(out), "%04u-%02u-%02u %02u:%02u:%02u",
                         dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
                if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            }
            return (long)((dt.hour << 16) | (dt.minute << 8) | dt.second);
        }
        case OS_CMD_PKG_INSTALL: {
            char name[64];
            if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)a1) != 0) return -1;
            return pkg_install(name);
        }
        case OS_CMD_PKG_REMOVE: {
            char name[64];
            if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)a1) != 0) return -1;
            char kbuf[1024];
            kbuf[0] = '\0';
            size_t cap = (a2 && a3 > 0) ? (a3 < sizeof(kbuf) ? (size_t)a3 : sizeof(kbuf)) : 0;
            int rc = pkg_remove_to_buf(name, kbuf, cap);
            if (cap > 0) {
                size_t len = strlen(kbuf) + 1;
                if (len > cap) len = cap;
                kbuf[len - 1] = '\0';
                if (copy_to_user((void *)(uintptr_t)a2, kbuf, len) != 0) return -1;
            }
            return rc;
        }
        case OS_CMD_PKG_UPDATE: {
            return pkg_update();
        }
        case OS_CMD_PKG_LIST: {
            pkg_list((bool)a1);
            return 0;
        }
        case OS_CMD_PKG_SHOW: {
            char name[64];
            if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)a1) != 0) return -1;
            char kbuf[1024];
            kbuf[0] = '\0';
            size_t cap = (a2 && a3 > 0) ? (a3 < sizeof(kbuf) ? (size_t)a3 : sizeof(kbuf)) : 0;
            int rc = pkg_show_to_buf(name, kbuf, cap);
            if (cap > 0) {
                size_t len = strlen(kbuf) + 1;
                if (len > cap) len = cap;
                kbuf[len - 1] = '\0';
                if (copy_to_user((void *)(uintptr_t)a2, kbuf, len) != 0) return -1;
            }
            return rc;
        }
        case OS_CMD_PKG_STATUS: {
            char kbuf[1024];
            kbuf[0] = '\0';
            size_t cap = (a1 && a2 > 0) ? (a2 < sizeof(kbuf) ? (size_t)a2 : sizeof(kbuf)) : 0;
            int rc = pkg_dpkg_list_to_buf(kbuf, cap);
            if (cap > 0) {
                size_t len = strlen(kbuf) + 1;
                if (len > cap) len = cap;
                kbuf[len - 1] = '\0';
                if (copy_to_user((void *)(uintptr_t)a1, kbuf, len) != 0) return -1;
            }
            return rc;
        }
        case OS_CMD_PKG_INSTALL_FILE: {
            char path[128];
            if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0) return -1;
            char resolved[256];
            process_t *proc = process_get_current();
            const char *cwd = proc ? process_get_cwd(proc) : "/";
            if (resolve_user_path(cwd, path, resolved, sizeof(resolved)) != 0) return -EINVAL;
            char kbuf[1024];
            kbuf[0] = '\0';
            size_t cap = (a2 && a3 > 0) ? (a3 < sizeof(kbuf) ? (size_t)a3 : sizeof(kbuf)) : 0;
            int rc = pkg_install_deb_file_to_buf(resolved, kbuf, cap);
            if (cap > 0) {
                size_t len = strlen(kbuf) + 1;
                if (len > cap) len = cap;
                kbuf[len - 1] = '\0';
                if (copy_to_user((void *)(uintptr_t)a2, kbuf, len) != 0) return -1;
            }
            return rc;
        }
        case OS_CMD_NOVAFS_STATUS: {
            novafs_print_stats();
            return 0;
        }
        case OS_CMD_NOVAFS_FSCK: {
            return novafs_fsck();
        }
        case OS_CMD_TTY_SIZE: {
            /* Calling process's console size: cols in bits 0..15, rows in
             * 16..31 (rows are the vtty default; the window height picks the
             * visible rows, so apps that need rows ask the GUI). */
            process_t *p = process_get_current();
            vtty_t *v = p ? (p->vtty ? p->vtty : console_boot()) : NULL;
            int cols = vtty_cols(v);
            int rows = vtty_rows(v);
            if (cols < 0) cols = 0;
            if (rows < 0) rows = 0;
            return (int32_t)(((uint32_t)rows << 16) | (uint32_t)cols);
        }
        case OS_CMD_FW: {
            extern void fw_get_stats(uint64_t *rx_dropped, uint64_t *tx_dropped);
            extern int fw_add_rule(uint8_t dir, uint8_t proto, uint32_t src_ip,
                                   uint32_t src_mask, uint16_t dst_port, uint8_t action);
            if (a1 == 0) {
                uint64_t rx_d = 0, tx_d = 0;
                fw_get_stats(&rx_d, &tx_d);
                char buf[128];
                int n = snprintf(buf, sizeof(buf),
                                 "Firewall: active (rx_dropped=%llu, tx_dropped=%llu)\n",
                                 (unsigned long long)rx_d, (unsigned long long)tx_d);
                if (n < 0) n = 0;
                if (a3 && copy_to_user((void *)(uintptr_t)a3, buf, (size_t)n + 1) != 0)
                    return -EFAULT;
                return n;
            }
            uint8_t proto = (uint8_t)((a2 >> 16) & 0xFFu);
            uint16_t port = (uint16_t)(a2 & 0xFFFFu);
            uint8_t act = (a1 == 2) ? 0 /* FW_DROP */ : 1 /* FW_ACCEPT */;
            return fw_add_rule(0 /* FW_DIR_IN */, proto, 0, 0, port, act);
        }
        case OS_CMD_INSTALLER_UNLOCK: {
            char name[32];
            if (copy_str_from_user(name, sizeof(name), (const char *)(uintptr_t)a1) != 0)
                return -EFAULT;
            const char *base = name;
            if (strncmp(base, "/dev/", 5) == 0) base += 5;
            extern block_device_t *blkdev_get(const char *n);
            block_device_t *d = blkdev_get(base);
            if (!d) return -ENOENT;
            d->installer_unlocked = true;
            d->read_only = false;
            kprintf("[INSTALLER] Explicit one-target write unlock granted for %s\n", d->name);
            return 0;
        }
        case OS_CMD_SYS_3DINFO: {
            extern void gpu_get_info(void *out);
            struct {
                const char *backend;
                uint16_t pci_vendor, pci_device;
                uint32_t width, height, num_capsets;
                bool virgl_enabled, edid_enabled, ctx_active;
            } gi;
            gpu_get_info(&gi);
            char buf[256];
            int n = snprintf(buf, sizeof(buf),
                "GPU Backend : %s\n"
                "PCI ID      : %04x:%04x\n"
                "Resolution  : %ux%u\n"
                "VirGL 3D    : %s (ctx=%d, capsets=%u)\n"
                "EDID        : %s\n"
                "SW Fallback : Q16.16 fixed-point rasterizer active\n",
                gi.backend ? gi.backend : "BGA",
                gi.pci_vendor, gi.pci_device,
                gi.width, gi.height,
                gi.virgl_enabled ? "enabled" : "unavailable",
                gi.ctx_active ? 1 : 0, gi.num_capsets,
                gi.edid_enabled ? "yes" : "no");
            if (n < 0) n = 0;
            if (a1 && a2 > 0) {
                size_t len = (size_t)n;
                if (len >= a2) len = a2 - 1;
                if (copy_to_user((void *)(uintptr_t)a1, buf, len) != 0)
                    return -EFAULT;
                char nul = '\0';
                if (copy_to_user((void *)(uintptr_t)(a1 + len), &nul, 1) != 0)
                    return -EFAULT;
                return (int32_t)len;
            }
            return 0;
        }
        case OS_CMD_DNS_SERVER: { /* read configured DNS IPv4 (host order) */
            extern uint32_t dns_get_server(void);
            uint32_t srv = dns_get_server();
            if (a1 && a2 >= sizeof(uint32_t)) {
                if (copy_to_user((void *)(uintptr_t)a1, &srv, sizeof(srv)) != 0)
                    return -EFAULT;
                return 0;
            }
            return (srv != 0) ? 1 : 0;
        }
        case OS_CMD_ARCHIVE_LIST: {
            os_archive_req_t req;
            if (copy_from_user(&req, (const void *)(uintptr_t)a1, sizeof(req)) != 0)
                return -EFAULT;
            req.src[sizeof(req.src) - 1] = '\0';
            char resolved[256];
            process_t *proc = process_get_current();
            const char *cwd = proc ? process_get_cwd(proc) : "/";
            if (resolve_user_path(cwd, req.src, resolved, sizeof(resolved)) != 0)
                return -EINVAL;
            archive_entry_t entries[64];
            int count = archive_list(resolved, entries, 64);
            if (count < 0) return count;
            char kbuf[2048];
            size_t off = 0;
            kbuf[0] = '\0';
            for (int i = 0; i < count && off + 8 < sizeof(kbuf); i++) {
                const char *kind = entries[i].is_dir ? "d" : "-";
                const char *meth = entries[i].method == 8 ? "deflate"
                                 : entries[i].method == 1 ? "rle" : "store";
                int w = snprintf(kbuf + off, sizeof(kbuf) - off,
                                 "%s %8u -> %8u  %-7s  %s\n",
                                 kind, (unsigned)entries[i].orig_size,
                                 (unsigned)entries[i].comp_size, meth,
                                 entries[i].name);
                if (w <= 0) break;
                if ((size_t)w >= sizeof(kbuf) - off) {
                    off = sizeof(kbuf) - 1;
                    break;
                }
                off += (size_t)w;
            }
            if (a2 && a3 > 0) {
                size_t cap = (a3 < sizeof(kbuf)) ? (size_t)a3 : sizeof(kbuf);
                size_t len = strlen(kbuf) + 1;
                if (len > cap) len = cap;
                kbuf[len - 1] = '\0';
                if (copy_to_user((void *)(uintptr_t)a2, kbuf, len) != 0)
                    return -EFAULT;
            }
            return count;
        }
        case OS_CMD_ARCHIVE_EXTRACT:
        case OS_CMD_ARCHIVE_CREATE:
        case OS_CMD_ARCHIVE_GZIP:
        case OS_CMD_ARCHIVE_GUNZIP:
        case OS_CMD_ARCHIVE_RLE: {
            os_archive_req_t req;
            if (copy_from_user(&req, (const void *)(uintptr_t)a1, sizeof(req)) != 0)
                return -EFAULT;
            req.src[sizeof(req.src) - 1] = '\0';
            req.dst[sizeof(req.dst) - 1] = '\0';
            process_t *proc = process_get_current();
            const char *cwd = proc ? process_get_cwd(proc) : "/";
            char rsrc[256], rdst[256];
            if (resolve_user_path(cwd, req.src, rsrc, sizeof(rsrc)) != 0)
                return -EINVAL;
            if (req.dst[0]) {
                if (resolve_user_path(cwd, req.dst, rdst, sizeof(rdst)) != 0)
                    return -EINVAL;
            } else {
                rdst[0] = '\0';
            }
            char kbuf[512];
            kbuf[0] = '\0';
            int rc = -1;
            if (cmd == OS_CMD_ARCHIVE_EXTRACT) {
                rc = archive_extract(rsrc, rdst[0] ? rdst : cwd, kbuf, sizeof(kbuf));
            } else if (cmd == OS_CMD_ARCHIVE_CREATE) {
                rc = archive_create(rsrc, rdst, req.format, kbuf, sizeof(kbuf));
            } else if (cmd == OS_CMD_ARCHIVE_GZIP) {
                rc = archive_gzip_file(rsrc, rdst[0] ? rdst : NULL, kbuf, sizeof(kbuf));
            } else if (cmd == OS_CMD_ARCHIVE_GUNZIP) {
                rc = archive_gunzip_file(rsrc, rdst[0] ? rdst : NULL, kbuf, sizeof(kbuf));
            } else {
                rc = req.format ? archive_rle_decompress_file(rsrc, rdst, kbuf, sizeof(kbuf))
                                : archive_rle_compress_file(rsrc, rdst, kbuf, sizeof(kbuf));
            }
            if (a2 && a3 > 0) {
                size_t cap = (a3 < sizeof(kbuf)) ? (size_t)a3 : sizeof(kbuf);
                size_t len = strlen(kbuf) + 1;
                if (len > cap) len = cap;
                kbuf[len - 1] = '\0';
                if (copy_to_user((void *)(uintptr_t)a2, kbuf, len) != 0)
                    return -EFAULT;
            }
            return rc;
        }
        default:
            return -1;
    }
}

static int32_t sys_abi_version_wrapper(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return (ABI_VERSION_MAJOR << 16) | (ABI_VERSION_MINOR << 8) | ABI_VERSION_PATCH;
}

static int32_t sys_getrandom_wrapper(uint64_t buf, uint64_t len, uint64_t flags, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)flags; (void)a4; (void)a5; (void)a6;
    if (!buf || len == 0) return -EINVAL;
    extern uint64_t aslr_rand(void);
    uint8_t kbuf[256];
    size_t rem = len;
    uintptr_t cur = buf;
    while (rem > 0) {
        size_t chunk = rem > sizeof(kbuf) ? sizeof(kbuf) : rem;
        for (size_t i = 0; i < chunk; i += 8) {
            uint64_t r = aslr_rand();
            size_t copy_bytes = (chunk - i < 8) ? (chunk - i) : 8;
            memcpy(&kbuf[i], &r, copy_bytes);
        }
        if (copy_to_user((void *)cur, kbuf, chunk) != 0) return -EFAULT;
        cur += chunk;
        rem -= chunk;
    }
    return (int32_t)len;
}

static int32_t sys_socket_wrapper(uint64_t domain, uint64_t type, uint64_t protocol, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return socket((int)domain, (int)type, (int)protocol);
}

static int32_t sys_bind_wrapper(uint64_t fd, uint64_t addr, uint64_t len, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    if (!addr) return -EINVAL;
    struct sockaddr kaddr;
    if (copy_from_user(&kaddr, (const void *)addr, sizeof(kaddr)) != 0) return -EFAULT;
    return bind((int)fd, &kaddr, (socklen_t)len);
}

static int32_t sys_listen_wrapper(uint64_t fd, uint64_t backlog, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return listen((int)fd, (int)backlog);
}

static int32_t sys_accept_wrapper(uint64_t fd, uint64_t addr, uint64_t len, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)len; (void)a4; (void)a5; (void)a6;
    struct sockaddr kaddr;
    socklen_t klen = sizeof(kaddr);
    int res = accept((int)fd, &kaddr, &klen);
    if (res >= 0 && addr) {
        copy_to_user((void *)addr, &kaddr, sizeof(kaddr));
    }
    return res;
}

static int32_t sys_connect_wrapper(uint64_t fd, uint64_t addr, uint64_t len, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    if (!addr) return -EINVAL;
    struct sockaddr kaddr;
    if (copy_from_user(&kaddr, (const void *)addr, sizeof(kaddr)) != 0) return -EFAULT;
    return connect((int)fd, &kaddr, (socklen_t)len);
}

static int32_t sys_poll_wrapper(uint64_t fds, uint64_t nfds, uint64_t timeout, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    if (!fds && nfds > 0) return -EINVAL;
    if (nfds == 0) return 0;
    if (nfds > 256) return -EINVAL;
    if (!in_user_range(fds, nfds * sizeof(struct pollfd))) return -EFAULT;
    struct pollfd *kfds = (struct pollfd *)kmalloc(nfds * sizeof(struct pollfd));
    if (!kfds) return -ENOMEM;
    if (copy_from_user(kfds, (const void *)(uintptr_t)fds,
                       nfds * sizeof(struct pollfd)) != 0) {
        kfree(kfds);
        return -EFAULT;
    }
    int ret = poll(kfds, (nfds_t)nfds, (int)timeout);
    if (ret >= 0) {
        if (copy_to_user((void *)(uintptr_t)fds, kfds,
                         nfds * sizeof(struct pollfd)) != 0) {
            kfree(kfds);
            return -EFAULT;
        }
    }
    kfree(kfds);
    return ret;
}

extern int dns_resolve(const char *hostname, uint32_t *out_ip);

static int32_t sys_dns_resolve_wrapper(uint64_t hostname, uint64_t out_ip, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (!hostname || !out_ip) return -EINVAL;
    if (!in_user_range(out_ip, sizeof(uint32_t))) return -EFAULT;
    char host[256];
    if (copy_str_from_user(host, sizeof(host), (const char *)(uintptr_t)hostname) != 0)
        return -EFAULT;
    uint32_t ip = 0;
    int ret = dns_resolve(host, &ip);
    if (ret != 0) return -EHOSTUNREACH;
    if (copy_to_user((void *)(uintptr_t)out_ip, &ip, sizeof(ip)) != 0)
        return -EFAULT;
    return 0;
}

static int32_t sys_dlopen_wrapper(uint64_t path, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    char kpath[256];
    if (copy_str_from_user(kpath, sizeof(kpath), (const char *)path) != 0) return -EFAULT;
    extern void *dlopen(const char *path);
    void *h = dlopen(kpath);
    return (int32_t)(uintptr_t)h;
}

static int32_t sys_dlsym_wrapper(uint64_t handle, uint64_t sym, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    char ksym[256];
    if (copy_str_from_user(ksym, sizeof(ksym), (const char *)sym) != 0) return -EFAULT;
    extern void *dlsym(void *handle, const char *symbol);
    void *res = dlsym((void *)handle, ksym);
    return (int32_t)(uintptr_t)res;
}

static int32_t sys_dlclose_wrapper(uint64_t handle, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    extern int dlclose(void *handle);
    return dlclose((void *)handle);
}

extern int printk_read(char *buf, size_t size, size_t *offset);

static int32_t sys_dmesg(uint64_t buf, uint64_t len, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (!buf || !len) return -EINVAL;
    if (!in_user_range((uintptr_t)buf, len)) return -EFAULT;
    size_t offset = 0;
    return printk_read((char *)(uintptr_t)buf, (size_t)len, &offset);
}

void syscall_init(void) {
    memset(syscall_table, 0, sizeof(syscall_table));

    syscall_table[SYS_EXIT]    = sys_exit;
    syscall_table[SYS_FORK]    = sys_fork;
    syscall_table[SYS_READ]    = sys_read;
    syscall_table[SYS_WRITE]   = sys_write;
    syscall_table[SYS_OPEN]    = sys_open;
    syscall_table[SYS_CLOSE]   = sys_close;
    syscall_table[SYS_OS_CONTROL] = sys_os_control;
    syscall_table[SYS_GETPID]  = sys_getpid;
    syscall_table[SYS_WAIT]    = sys_wait;
    syscall_table[SYS_KILL]    = sys_kill;
    syscall_table[SYS_SLEEP]   = sys_sleep;
    syscall_table[SYS_YIELD]   = sys_yield;
    syscall_table[SYS_TIME]    = sys_time;
    syscall_table[SYS_PUTCHAR] = sys_putchar;
    syscall_table[SYS_GETCHAR] = sys_getchar;
    syscall_table[SYS_PS]      = sys_ps;
    syscall_table[SYS_UPTIME]  = sys_uptime;
    syscall_table[SYS_MEMINFO] = sys_meminfo;
    /* Section D (see kernel/sched_ext.c, threads.c, sync.c, rlimit.c) */
    extern int32_t sched_sys_nice(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sched_sys_getpriority(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sched_sys_setpriority(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sched_sys_cputime(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t thr_sys_clone(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t thr_sys_set_tls(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t thr_sys_setaffinity(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t thr_sys_getaffinity(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_sem_init(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_sem_wait(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_sem_post(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_sem_destroy(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_cond_init(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_cond_wait(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_cond_signal(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_cond_broadcast(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sync_sys_futex(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t rl_sys_getrlimit(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t rl_sys_setrlimit(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    syscall_table[SYS_NICE]           = sched_sys_nice;
    syscall_table[SYS_GETPRIORITY]    = sched_sys_getpriority;
    syscall_table[SYS_SETPRIORITY]    = sched_sys_setpriority;
    syscall_table[SYS_CPUTIME]        = sched_sys_cputime;
    syscall_table[SYS_CLONE]          = thr_sys_clone;
    syscall_table[SYS_SET_TLS]        = thr_sys_set_tls;
    syscall_table[SYS_SCHED_SETAFFINITY] = thr_sys_setaffinity;
    syscall_table[SYS_SCHED_GETAFFINITY] = thr_sys_getaffinity;
    syscall_table[SYS_SEM_INIT]       = sync_sys_sem_init;
    syscall_table[SYS_SEM_WAIT]       = sync_sys_sem_wait;
    syscall_table[SYS_SEM_POST]       = sync_sys_sem_post;
    syscall_table[SYS_SEM_DESTROY]    = sync_sys_sem_destroy;
    syscall_table[SYS_COND_INIT]      = sync_sys_cond_init;
    syscall_table[SYS_COND_WAIT]      = sync_sys_cond_wait;
    syscall_table[SYS_COND_SIGNAL]    = sync_sys_cond_signal;
    syscall_table[SYS_COND_BROADCAST] = sync_sys_cond_broadcast;
    syscall_table[SYS_FUTEX]          = sync_sys_futex;
    syscall_table[SYS_GETRLIMIT]      = rl_sys_getrlimit;
    syscall_table[SYS_SETRLIMIT]      = rl_sys_setrlimit;

    syscall_table[SYS_WAIT]    = sys_wait;
    syscall_table[SYS_EXEC]    = sys_execve;  /* SYS_EXEC is alias for SYS_EXECVE */
    syscall_table[SYS_EXECVE]  = sys_execve;
    syscall_table[SYS_GETCWD]  = sys_getcwd;
    syscall_table[SYS_CHDIR]   = sys_chdir;
    syscall_table[SYS_MKDIR]   = sys_mkdir;
    syscall_table[SYS_UNLINK]  = sys_unlink;
    syscall_table[SYS_READDIR] = sys_readdir;
    syscall_table[SYS_REBOOT]  = sys_power_reboot;
    syscall_table[SYS_SHUTDOWN] = sys_power_shutdown;
    syscall_table[SYS_SHUTDOWN_SOCK] = sys_socket_shutdown_wrapper;
    syscall_table[SYS_MMAP]    = syscall_mmap;
    syscall_table[SYS_MUNMAP]  = syscall_munmap;
    syscall_table[SYS_MPROTECT] = syscall_mprotect;
    syscall_table[SYS_SHMGET]  = sys_shmget;
    syscall_table[SYS_SHMCTL]  = sys_shmctl;
    syscall_table[SYS_GUI_CREATE_SURFACE] = sys_gui_create_surface;
    syscall_table[SYS_GUI_BLIT_SURFACE]   = sys_gui_blit_surface;
    syscall_table[SYS_GUI_INVALIDATE]     = sys_gui_invalidate;
    syscall_table[SYS_GUI_GET_FB_INFO]    = sys_gui_get_fb_info;
    syscall_table[SYS_GUI_INIT]                  = sys_gui_init;
    syscall_table[SYS_GUI_CREATE_WINDOW]         = sys_gui_create_window;
    syscall_table[SYS_GUI_DESTROY_WINDOW]        = sys_gui_destroy_window;
    syscall_table[SYS_GUI_RENDER_FRAME]          = sys_gui_render_frame;
    syscall_table[SYS_GUI_SET_FRAMEBUFFER]       = sys_gui_set_framebuffer;
    syscall_table[SYS_GUI_WINDOW_COUNT]          = sys_gui_window_count;
    /* sys_gui_get_window REMOVED - violated FFI invariant 4 (returned raw kernel pointer) */
    syscall_table[SYS_GUI_PUSH_KEY_EVENT]        = sys_gui_push_key_event;
    syscall_table[SYS_GUI_PUSH_MOUSE_EVENT]      = sys_gui_push_mouse_event;
    syscall_table[SYS_GUI_FOCUS_WINDOW]          = sys_gui_focus_window;
    syscall_table[SYS_GUI_SET_WINDOW_TITLE]      = sys_gui_set_window_title;
    syscall_table[SYS_GUI_GET_WINDOW_RECT]       = sys_gui_get_window_rect;
    syscall_table[SYS_GUI_SET_WINDOW_RECT]       = sys_gui_set_window_rect;
    syscall_table[SYS_IPC_PORT_CREATE]       = sys_ipc_port_create;
    syscall_table[SYS_IPC_PORT_DESTROY]      = sys_ipc_port_destroy;
    syscall_table[SYS_IPC_PORT_SEND]         = sys_ipc_port_send;
    syscall_table[SYS_IPC_PORT_RECV]         = sys_ipc_port_recv;
    syscall_table[SYS_IPC_PORT_FIND]         = sys_ipc_port_find;
    syscall_table[SYS_IPC_CAP_GRANT]         = sys_ipc_cap_grant;
    syscall_table[SYS_IPC_CAP_REVOKE]        = sys_ipc_cap_revoke;
    syscall_table[SYS_IPC_SHM_CREATE]        = sys_ipc_shm_create;
    syscall_table[SYS_IPC_SHM_ATTACH]        = sys_ipc_shm_attach;
    syscall_table[SYS_IPC_SHM_DETACH]        = sys_ipc_shm_detach;
    syscall_table[SYS_IPC_SHM_DESTROY]       = sys_ipc_shm_destroy;
    syscall_table[SYS_IPC_EVENT_SUBSCRIBE]   = sys_ipc_event_subscribe;
    syscall_table[SYS_IPC_EVENT_PUBLISH]     = sys_ipc_event_publish;
    syscall_table[SYS_MYDP_CREATE_SURFACE]   = sys_mydp_create_surface;
    syscall_table[SYS_MYDP_ATTACH_BUFFER]    = sys_mydp_attach_buffer;
    syscall_table[SYS_MYDP_COMMIT]           = sys_mydp_commit;
    syscall_table[SYS_MYDP_DAMAGE]           = sys_mydp_damage;
    syscall_table[SYS_MYDP_CLOSE_SURFACE]    = sys_mydp_close_surface;
    syscall_table[SYS_MYDP_GET_FB_INFO]      = sys_mydp_get_fb_info;
    extern int32_t sig_sys_sigaction(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_sigprocmask(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_sigsuspend(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_sigtimedwait(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_setpgid(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_getpgrp(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_setsid(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_getsid(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_killpg(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t sig_sys_waitpid(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    extern int32_t thr_sys_set_tls(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    syscall_table[SYS_SIGSUSPEND]      = sig_sys_sigsuspend;
    syscall_table[SYS_SIGTIMEDWAIT]    = sig_sys_sigtimedwait;
    syscall_table[SYS_SETPGID]         = sig_sys_setpgid;
    syscall_table[SYS_GETPGRP]         = sig_sys_getpgrp;
    syscall_table[SYS_SETSID]          = sig_sys_setsid;
    syscall_table[SYS_GETSID]          = sig_sys_getsid;
    syscall_table[SYS_KILLPG]          = sig_sys_killpg;
    syscall_table[SYS_WAITPID]         = sig_sys_waitpid;
    syscall_table[SYS_SET_THREAD_AREA] = thr_sys_set_tls;

    syscall_table[SYS_SIGACTION]      = sys_sigaction_wrapper;
    syscall_table[SYS_SIGRETURN]      = sys_sigreturn_wrapper;
    syscall_table[SYS_SIGPROCMASK]    = sys_sigprocmask_wrapper;

    /* Professional ABI Versioning & Subsystem Extensions */
    syscall_table[SYS_ABI_VERSION]    = sys_abi_version_wrapper;
    syscall_table[SYS_GETRANDOM]      = sys_getrandom_wrapper;
    syscall_table[SYS_SOCKET]         = sys_socket_wrapper;
    syscall_table[SYS_BIND]           = sys_bind_wrapper;
    syscall_table[SYS_LISTEN]         = sys_listen_wrapper;
    syscall_table[SYS_ACCEPT]         = sys_accept_wrapper;
    syscall_table[SYS_CONNECT]        = sys_connect_wrapper;
    syscall_table[SYS_POLL]           = sys_poll_wrapper;
    syscall_table[SYS_DNS_RESOLVE]  = sys_dns_resolve_wrapper;
    syscall_table[SYS_DLOPEN]         = sys_dlopen_wrapper;
    syscall_table[SYS_DLSYM]          = sys_dlsym_wrapper;
    syscall_table[SYS_DLCLOSE]        = sys_dlclose_wrapper;
    syscall_table[SYS_LSEEK]          = sys_lseek;

    /* User-space file operations */
    syscall_table[SYS_FILE_READ]      = sys_file_read_wrapper;
    syscall_table[SYS_FILE_WRITE]     = sys_file_write_wrapper;
    syscall_table[SYS_FILE_CREATE]    = sys_file_create_wrapper;
    syscall_table[SYS_FILE_DELETE]    = sys_file_delete_wrapper;
    syscall_table[SYS_FILE_LIST]      = sys_file_list_wrapper;
    syscall_table[SYS_FILE_INFO]      = sys_file_info_wrapper;
    syscall_table[SYS_DMESG]          = sys_dmesg;

    /* Credential syscalls (178-186) */
    syscall_table[SYS_GETUID]         = sys_getuid;
    syscall_table[SYS_SETUID]         = sys_setuid;
    syscall_table[SYS_GETGID]         = sys_getgid;
    syscall_table[SYS_SETGID]         = sys_setgid;
    syscall_table[SYS_GETEUID]        = sys_geteuid;
    syscall_table[SYS_GETEGID]        = sys_getegid;
    syscall_table[SYS_ELEVATE]        = sys_elevate;
    syscall_table[SYS_SANDBOX]        = sys_sandbox;
    syscall_table[SYS_PERM_REQUEST]   = sys_perm_request;

    kprintf("[SYSCALL] System call interface initialized (ABI v%d.%d.%d, %d calls)\n",
            ABI_VERSION_MAJOR, ABI_VERSION_MINOR, ABI_VERSION_PATCH, NUM_SYSCALLS);
}

/* User-space file operations */
static int32_t sys_file_read_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6) {
    /* a1=path_ptr, a2=buf_ptr, a3=buf_size, a4=offset */
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -EPERM;

    char path[256];
    if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0)
        return -EFAULT;

    vfs_node_t *node = vfs_resolve_path(path);
    if (!node || !(node->flags & VFS_FILE)) return -ENOENT;

    uint32_t offset = (uint32_t)a4;
    uint32_t size = (uint32_t)a3;
    if (size > 65536) size = 65536;  /* Max read size */

    uint8_t *buf = kmalloc(size);
    if (!buf) return -ENOMEM;

    int read = vfs_read(node, offset, size, buf);
    if (read < 0) {
        kfree(buf);
        return read;
    }

    if (copy_to_user((void *)(uintptr_t)a2, buf, (size_t)read) != 0) {
        kfree(buf);
        return -EFAULT;
    }

    kfree(buf);
    return (int32_t)read;
}

static int32_t sys_file_write_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    /* a1=path_ptr, a2=buf_ptr, a3=buf_size, a4=offset */
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -EPERM;

    char path[256];
    if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0)
        return -EFAULT;

    vfs_node_t *node = vfs_resolve_path(path);
    if (!node || !(node->flags & VFS_FILE)) return -ENOENT;

    uint32_t offset = (uint32_t)a4;
    uint32_t size = (uint32_t)a3;
    if (size > 65536) size = 65536;

    uint8_t *buf = kmalloc(size);
    if (!buf) return -ENOMEM;

    if (copy_from_user(buf, (const void *)(uintptr_t)a2, size) != 0) {
        kfree(buf);
        return -EFAULT;
    }

    int written = vfs_write(node, offset, size, buf);
    kfree(buf);
    return (int32_t)written;
}

static int32_t sys_file_create_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                       uint64_t a4, uint64_t a5, uint64_t a6) {
    /* a1=path_ptr, a2=flags */
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -EPERM;
    if (!os_control_is_authenticated()) return -EPERM;

    char path[256];
    if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0)
        return -EFAULT;

    /* Simple file creation - find parent directory */
    char parent[256], name[64];
    int last_slash = -1;
    for (int i = 0; path[i]; i++) {
        if (path[i] == '/') last_slash = i;
    }
    if (last_slash <= 0) return -EINVAL;

    strncpy(parent, path, last_slash);
    parent[last_slash] = '\0';
    strncpy(name, path + last_slash + 1, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';

    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir || !(dir->flags & VFS_DIRECTORY)) return -ENOENT;

    /* Create file */
    if (dir->create) {
        return dir->create(dir, name, 0);
    }
    return -ENOSYS;
}

static int32_t sys_file_delete_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                       uint64_t a4, uint64_t a5, uint64_t a6) {
    /* a1=path_ptr */
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -EPERM;
    if (!os_control_is_authenticated()) return -EPERM;

    char path[256];
    if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0)
        return -EFAULT;

    /* Find parent directory */
    char parent[256], name[64];
    int last_slash = -1;
    for (int i = 0; path[i]; i++) {
        if (path[i] == '/') last_slash = i;
    }
    if (last_slash <= 0) return -EINVAL;

    strncpy(parent, path, last_slash);
    parent[last_slash] = '\0';
    strncpy(name, path + last_slash + 1, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';

    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir || !(dir->flags & VFS_DIRECTORY)) return -ENOENT;

    /* Delete file */
    if (dir->unlink) {
        return dir->unlink(dir, name);
    }
    return -ENOSYS;
}

static int32_t sys_file_list_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6) {
    /* a1=path_ptr, a2=buf_ptr, a3=buf_size */
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -EPERM;

    char path[256];
    if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0)
        return -EFAULT;

    vfs_node_t *dir = vfs_resolve_path(path);
    if (!dir || !(dir->flags & VFS_DIRECTORY)) return -ENOENT;

    if (!dir->readdir) return -ENOSYS;

    uint32_t size = (uint32_t)a3;
    if (size < 16) return -EINVAL;
    if (size > 65536) size = 65536;
    uint8_t *buf = kmalloc(size);
    if (!buf) return -ENOMEM;

    uint32_t pos = 0;
    for (uint32_t i = 0; pos < size - 256 && i < 1000; i++) {
        vfs_node_t *child = dir->readdir(dir, i);
        if (!child) break;

        /* Write filename and flags */
        int name_len = strlen(child->name);
        if (name_len > 255) name_len = 255;
        if (pos + name_len + 16 >= size) break;

        memcpy(buf + pos, child->name, name_len);
        pos += name_len;
        buf[pos++] = '\0';
        buf[pos++] = (child->flags & VFS_DIRECTORY) ? 1 : 0;
        buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
    }

    if (copy_to_user((void *)(uintptr_t)a2, buf, pos) != 0) {
        kfree(buf);
        return -EFAULT;
    }

    kfree(buf);
    return (int32_t)pos;
}

static int32_t sys_file_info_wrapper(uint64_t a1, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6) {
    /* a1=path_ptr, a2=info_ptr */
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -EPERM;

    char path[256];
    if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0)
        return -EFAULT;

    vfs_node_t *node = vfs_resolve_path(path);
    if (!node) return -ENOENT;

    /* Simple file info structure */
    struct file_info {
        uint64_t size;
        uint32_t flags;
        uint32_t type;
    } info;

    info.size = node->length;
    info.flags = node->flags;
    info.type = (node->flags & VFS_DIRECTORY) ? 1 : 0;

    if (copy_to_user((void *)(uintptr_t)a2, &info, sizeof(info)) != 0)
        return -EFAULT;

    return 0;
}

/* Called from syscall_entry in ASM.  Args follow the SysV convention:
 * rdi, rsi, rdx, r10, r8, r9.  Errors are returned as negative errno values. */
void syscall_dispatch(registers_t *regs) {
    uint32_t syscall_num = regs->rax;
    g_current_regs = regs;

    if (syscall_num >= NUM_SYSCALLS || !syscall_table[syscall_num]) {
        kprintf("[SYSCALL] Invalid syscall number: %d\n", syscall_num);
        regs->rax = (uint64_t)-ENOSYS;
        return;
    }

    regs->rax = (uint64_t)syscall_table[syscall_num](
        regs->rdi,    /* arg1 */
        regs->rsi,    /* arg2 */
        regs->rdx,    /* arg3 */
        regs->r10,    /* arg4 */
        regs->r8,     /* arg5 */
        regs->r9      /* arg6 */
    );

    /* D5: deliver a queued signal before returning to user mode. Runs after
     * the return value is set so handlers see the completed syscall. */
    if ((regs->cs & 3) == 3) {
        extern void signals_maybe_deliver(registers_t *regs);
        signals_maybe_deliver(regs);
    }
}
