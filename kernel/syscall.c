#include "syscall.h"
#include "process.h"
#include "heap.h"
#include "timer.h"
#include "idt.h"
#include "mmap.h"
#include "shm.h"
#include "ipc.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#include "../drivers/screen.h"
#include "../drivers/keyboard.h"
#include "../drivers/rtc.h"
#include "../fs/vfs.h"
#include "vtty.h"
#include "../include/rust_gui.h"
#include "../gui/wm.h"
#include "../gui/desktop.h"
#include "../gui/login.h"
#include "../drivers/mouse.h"
#include "../gui/theme.h"
#include "../drivers/ac97.h"
#include "../drivers/driver.h"
#include "../drivers/pci.h"
#include "storage.h"
#include "power_net.h"
#include "../net/socket.h"
#include "pkg.h"
#include "../fs/novafs.h"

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
    if ((uintptr_t)src < USER_ADDR_MIN) return -1;
    size_t i = 0;
    stac();
    for (; i < dst_size - 1; i++) {
        char c = src[i];
        dst[i] = c;
        if (c == '\0') { clac(); return 0; }
    }
    clac();
    dst[dst_size - 1] = '\0';
    return -1;  /* no NUL within capacity */
}

typedef int32_t (*syscall_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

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

    /* Console output goes to the process's virtual terminal. The boot terminal
     * is mirrored to serial by the console writer, so a headless boot still
     * sees kernel log output while a windowed shell does not pollute it. */
    vtty_t *cv = proc->vtty ? proc->vtty : console_boot();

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
            } else {
                for (uint32_t i = 0; i < n; i++) screen_putchar(bounce[i]);
                screen_sync_vga();
            }
            total += n;
            continue;
        }
        int bytes = vfs_write(node, proc->fd_table[fd].offset + total, n, bounce);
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
    vfs_node_t *node = vfs_resolve_path(path_buf);
    if (!node) return -1;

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
    if (cv) vtty_putc(cv, (char)c);
    else  { screen_putchar((char)c); screen_sync_vga(); }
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

static int32_t sys_execve(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a6; (void)a6;
    char path_buf[256];
    if (copy_str_from_user(path_buf, sizeof(path_buf),
                           (const char *)(uintptr_t)a1) != 0) return -1;
    const char *path = path_buf;
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node) return -1;
    uint32_t size = node->length;
    if (size == 0) return -1;
    uint8_t *data = (uint8_t *)kmalloc(size);
    if (!data) return -1;
    int bytes = vfs_read(node, 0, size, data);
    if (bytes < 0 || (uint32_t)bytes != size) {
        kfree(data);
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
    process_t *proc = process_create_user(name, data, size);
    kfree(data);
    if (!proc) return -1;
    return proc->pid;
}

/* --- mmap/munmap/mprotect Syscalls --- */

static int32_t syscall_mmap(uint64_t addr, uint64_t length, uint64_t prot,
                            uint64_t flags, uint64_t fd, uint64_t offset) {
    process_t *proc = process_get_current();
    if (!proc) return (int32_t)(uintptr_t)MAP_FAILED;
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

/* --- GUI Syscalls (Phase 3: Go Shell -> Rust GUI) --- */

extern void *rust_gui_create_surface(int width, int height);
extern int rust_gui_blit_surface(void *surface, int x, int y);
extern void rust_gui_invalidate_window(uint64_t id, int32_t x, int32_t y, int32_t w, int32_t h);
extern void rust_gui_get_fb_info(int *width, int *height, int *pitch);

/* --- MYDP Syscalls (Phase 5) --- */
extern void rust_gui_destroy_window(uint64_t id);

/* Surface handle registry - opaque handles instead of raw pointers */
#define MAX_SURFACES 64
static void *surface_registry[MAX_SURFACES];

static void *surface_lookup(uint64_t handle) {
    if (handle == 0 || handle >= MAX_SURFACES) return NULL;
    return surface_registry[handle];
}

static uint64_t surface_register(void *surf) {
    if (!surf) return 0;
    for (uint64_t i = 1; i < MAX_SURFACES; i++) {
        if (surface_registry[i] == NULL) {
            surface_registry[i] = surf;
            return i;
        }
    }
    return 0;  /* Registry full */
}

static int32_t sys_gui_create_surface(uint64_t w, uint64_t h, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    void *surf = rust_gui_create_surface((int)w, (int)h);
    uint64_t handle = surface_register(surf);
    return (int32_t)handle;
}

static int32_t sys_gui_blit_surface(uint64_t surf_handle, uint64_t x, uint64_t y,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    void *surf = surface_lookup(surf_handle);
    if (!surf) return -1;
    return rust_gui_blit_surface(surf, (int)x, (int)y);
}

static int32_t sys_gui_invalidate(uint64_t id, uint64_t x, uint64_t y,
                                  uint64_t w, uint64_t h, uint64_t a6) {
    (void)a6;
    rust_gui_invalidate_window(id, (int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
    return 0;
}

static int32_t sys_gui_get_fb_info(uint64_t w_ptr, uint64_t h_ptr, uint64_t p_ptr,
                                   uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    int width, height, pitch;
    rust_gui_get_fb_info(&width, &height, &pitch);

    if (copy_to_user((void *)(uintptr_t)w_ptr, &width, sizeof(width)) != 0) return -1;
    if (copy_to_user((void *)(uintptr_t)h_ptr, &height, sizeof(height)) != 0) return -1;
    if (copy_to_user((void *)(uintptr_t)p_ptr, &pitch, sizeof(pitch)) != 0) return -1;
    return 0;
}

/* --- Extended GUI Syscalls for Java/GraalVM (Phase 4) --- */

static int32_t sys_gui_init(uint64_t width, uint64_t height, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return rust_gui_init((uint32_t)width, (uint32_t)height);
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

    window_id_t id = rust_gui_create_window(title_buf, (int32_t)x, (int32_t)y,
                                            (int32_t)w, (int32_t)h);
    return (int32_t)id;
}

static int32_t sys_gui_destroy_window(uint64_t id, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    rust_gui_destroy_window((window_id_t)id);
    return 0;
}

static int32_t sys_gui_render_frame(uint64_t a1, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return rust_gui_render_frame();
}

static int32_t sys_gui_set_framebuffer(uint64_t fb, uint64_t width, uint64_t height,
                                       uint64_t pitch, uint64_t a5, uint64_t a6) {
    (void)a5; (void)a6;
    /* SECURITY: Validate framebuffer pointer is in user space range
     * This prevents arbitrary kernel memory write primitives */
    if (!in_user_range(fb, (size_t)(pitch * height))) {
        return -1;
    }
    rust_gui_set_framebuffer((uint32_t *)(uintptr_t)fb, (uint32_t)width,
                             (uint32_t)height, (uint32_t)pitch);
    return 0;
}

static int32_t sys_gui_window_count(uint64_t a1, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return rust_gui_window_count();
}

/* sys_gui_get_window REMOVED - violated FFI.md invariant 4 (returned raw kernel pointer)
 * No kernel callers existed. Use sys_gui_get_window_rect for window properties instead. */

static int32_t sys_gui_push_key_event(uint64_t event_type, uint64_t scancode,
                                      uint64_t ascii, uint64_t modifiers,
                                      uint64_t a5, uint64_t a6) {
    (void)a5; (void)a6;
    rust_gui_push_key_event((uint8_t)event_type, (uint8_t)scancode,
                            (uint8_t)ascii, (uint32_t)modifiers);
    return 0;
}

static int32_t sys_gui_push_mouse_event(uint64_t event_type, uint64_t x,
                                        uint64_t y, uint64_t button,
                                        uint64_t delta, uint64_t a6) {
    (void)a6;
    rust_gui_push_mouse_event((uint8_t)event_type, (int32_t)x, (int32_t)y,
                              (uint8_t)button, (int32_t)delta);
    return 0;
}

static int32_t sys_gui_focus_window(uint64_t id, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return rust_gui_focus_window((window_id_t)id);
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

    return rust_gui_set_window_title((window_id_t)id, title_buf);
}

static int32_t sys_gui_get_window_rect(uint64_t id, uint64_t rect_ptr,
                                       uint64_t a3, uint64_t a4,
                                       uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    rect_t rect;
    int result = rust_gui_get_window_rect((window_id_t)id, &rect);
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

    return rust_gui_set_window_rect((window_id_t)id, &rect);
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

    extern void *rust_gui_create_surface(int width, int height);
    void *surface = rust_gui_create_surface((int)width, (int)height);
    
    if (copy_to_user((void *)(uintptr_t)surface_ptr, &surface, sizeof(surface)) != 0)
        return -1;
    return surface ? 0 : -1;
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
    rust_gui_invalidate_window(surface_id, 0, 0, 0, 0);
    return 0;
}

static int32_t sys_mydp_damage(uint64_t surface_id, uint64_t x, uint64_t y,
                               uint64_t w, uint64_t h, uint64_t a6) {
    (void)a6;
    rust_gui_invalidate_window(surface_id, (int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
    return 0;
}

static int32_t sys_mydp_close_surface(uint64_t surface_id, uint64_t a2, uint64_t a3,
                                      uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    rust_gui_destroy_window(surface_id);
    return 0;
}

static int32_t sys_mydp_get_fb_info(uint64_t width_ptr, uint64_t height_ptr, uint64_t pitch_ptr,
                                    uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    process_t *proc = process_get_current();
    if (!proc) return -1;

    int width, height, pitch;
    extern void rust_gui_get_fb_info(int *width, int *height, int *pitch);
    rust_gui_get_fb_info(&width, &height, &pitch);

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
    return sys_sigaction((int)signum, (const struct sigaction *)(uintptr_t)act_ptr,
                         (struct sigaction *)(uintptr_t)oldact_ptr);
}

static int32_t sys_sigprocmask_wrapper(uint64_t how, uint64_t set_ptr, uint64_t oldset_ptr,
                                       uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_sigprocmask((int)how, (const uint32_t *)(uintptr_t)set_ptr,
                           (uint32_t *)(uintptr_t)oldset_ptr);
}

static int32_t sys_sigreturn_wrapper(uint64_t saved_regs_ptr, uint64_t a2, uint64_t a3,
                                     uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_sigreturn((registers_t *)(uintptr_t)saved_regs_ptr);
}

/* --- OS Control Syscall --- */
static int32_t sys_os_control(uint64_t cmd, uint64_t a1, uint64_t a2, uint64_t a3,
                              uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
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
                strcat(out, names[i]);
                if (i < cnt - 1) strcat(out, " ");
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
                    char item[64];
                    snprintf(item, sizeof(item), "[%d] %s%s\n", (int)w->id, w->title, w->focused ? " *" : "");
                    strcat(out, item);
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
                strcat(out, line);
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
                    strcat(out, line);
                }
            }
            if (out[0] == '\0') strcpy(out, "No portable devices attached.\n");
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            return 0;
        }
        case OS_CMD_DRIVER_LIST: {
            int n = driver_count();
            char out[1024] = "";
            for (int i = 0; i < n; i++) {
                const myos_driver_info_t *d = driver_get(i);
                if (d) {
                    char line[128];
                    snprintf(line, sizeof(line), "%s (%s, %s): %s\n",
                             d->name, d->category, d->status, d->description);
                    if (strlen(out) + strlen(line) < sizeof(out) - 1) {
                        strcat(out, line);
                    }
                }
            }
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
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
                    if (strlen(out) + strlen(line) < sizeof(out) - 1) {
                        strcat(out, line);
                    }
                }
            }
            if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            return n;
        }
        case OS_CMD_POWER_STATUS: {
            power_state_t p;
            power_get_state(&p);
            if (a1 && a2 > 0) {
                char out[256];
                snprintf(out, sizeof(out), "Power: %s | Battery: %u%% | Voltage: %u mV\nStatus: %s\nStandby: %s\n",
                         p.is_charging ? "AC Online (Charging)" : "Battery (Discharging)",
                         p.battery_percent, p.voltage_mv, p.status_str,
                         p.is_standby ? "Active" : "Normal");
                if (copy_to_user((void *)(uintptr_t)a1, out, strlen(out) + 1) != 0) return -1;
            }
            return (long)p.battery_percent;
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
            return pkg_remove(name);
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
            pkg_show(name);
            return 0;
        }
        case OS_CMD_PKG_STATUS: {
            pkg_dpkg_list();
            return 0;
        }
        case OS_CMD_PKG_INSTALL_FILE: {
            char path[128];
            if (copy_str_from_user(path, sizeof(path), (const char *)(uintptr_t)a1) != 0) return -1;
            return pkg_install_deb_file(path);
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
    return poll((struct pollfd *)fds, (nfds_t)nfds, (int)timeout);
}

extern int dns_resolve(const char *hostname, uint32_t *out_ip);

static int32_t sys_dns_resolve_wrapper(uint64_t hostname, uint64_t out_ip, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (!hostname || !out_ip) return -EINVAL;
    const char *h = (const char *)hostname;
    uint32_t ip = 0;
    int ret = dns_resolve(h, &ip);
    if (ret != 0) return -EHOSTUNREACH;
    *(uint32_t *)out_ip = ip;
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
    syscall_table[SYS_EXECVE]  = sys_execve;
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

    /* User-space file operations */
    syscall_table[SYS_FILE_READ]      = sys_file_read_wrapper;
    syscall_table[SYS_FILE_WRITE]     = sys_file_write_wrapper;
    syscall_table[SYS_FILE_CREATE]    = sys_file_create_wrapper;
    syscall_table[SYS_FILE_DELETE]    = sys_file_delete_wrapper;
    syscall_table[SYS_FILE_LIST]      = sys_file_list_wrapper;
    syscall_table[SYS_FILE_INFO]      = sys_file_info_wrapper;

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
    if (size > 65536) size = 65536;
    uint8_t *buf = kmalloc(size);
    if (!buf) return -ENOMEM;

    uint32_t pos = 0;
    for (uint32_t i = 0; pos < size - 256 && i < 1000; i++) {
        vfs_node_t *child = dir->readdir(dir, i);
        if (!child) break;

        /* Write filename and flags */
        int name_len = strlen(child->name);
        if (pos + name_len + 8 >= size) break;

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
}
