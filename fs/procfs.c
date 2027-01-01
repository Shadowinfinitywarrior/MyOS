#include "procfs.h"
#include "ramfs.h"
#include "../kernel/heap.h"
#include "../kernel/pmm.h"
#include "../kernel/process.h"
#include "../kernel/timer.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

/* procfs - synthetic /proc files. Each file's content is regenerated on
 * every read by a generator callback, then served through the ordinary
 * ramfs read path (offset handling, VFS length). Generators write into the
 * node's own ramfs buffer, so files stay small and self-contained. */

#define PROC_BUF_CAP 4096

typedef int (*proc_gen_t)(char *buf, size_t cap);

/* The first member of ramfs_node_t is the vfs_node_t, so a ramfs file node
 * can be inspected directly. */
static int proc_dyn_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf) {
    if (!node) return -1;
    ramfs_node_t *rn = (ramfs_node_t *)node;
    proc_gen_t gen = (proc_gen_t)(uintptr_t)node->private_data;
    if (!gen || !rn->data || !rn->capacity) return -1;
    int len = gen((char *)rn->data, (size_t)rn->capacity);
    if (len < 0) len = 0;
    rn->size = (uint64_t)len;
    rn->vfs.length = rn->size;
    return ramfs_read(node, offset, size, buf);
}

static vfs_node_t *proc_add_file(vfs_node_t *dir, const char *name, proc_gen_t gen) {
    vfs_node_t *f = ramfs_create_file(dir, name);
    if (!f) return NULL;
    ramfs_node_t *rn = (ramfs_node_t *)f;
    rn->data = (uint8_t *)kmalloc_tagged(PROC_BUF_CAP, HEAP_TAG_PROCFS);
    if (!rn->data) return NULL;
    rn->capacity = PROC_BUF_CAP;
    rn->size = 0;
    f->private_data = (void *)(uintptr_t)gen;
    f->read = proc_dyn_read;
    return f;
}

static int gen_meminfo(char *buf, size_t cap) {
    uint64_t total = pmm_get_total_pages();
    uint64_t free = pmm_get_free_pages();
    uint64_t used = (total > free) ? total - free : 0;
    size_t heap_used = 0, heap_free = 0;
    heap_stats(&heap_used, &heap_free);
    return ksprintf(buf, cap,
        "MemTotal: %u MiB\n"
        "MemFree: %u MiB\n"
        "MemUsed: %u MiB\n"
        "HeapUsed: %u KiB\n"
        "HeapFree: %u KiB\n"
        "Processes: %u\n",
        (unsigned)(total * 4096ULL / (1024 * 1024)),
        (unsigned)(free * 4096ULL / (1024 * 1024)),
        (unsigned)(used * 4096ULL / (1024 * 1024)),
        (unsigned)(heap_used / 1024),
        (unsigned)(heap_free / 1024),
        (unsigned)process_count());
}

static int gen_uptime(char *buf, size_t cap) {
    uint32_t secs = timer_get_seconds();
    return ksprintf(buf, cap, "%u.%02u\n", secs, 0u);
}

static int gen_memleaks(char *buf, size_t cap) {
    size_t n = heap_leak_report(buf, cap);
    if (n + 1 < cap) buf[n] = '\0';
    return (int)n;
}

static int gen_version(char *buf, size_t cap) {
    return ksprintf(buf, cap, "MyOS x86_64 (QEMU-verified build)\n");
}

vfs_node_t *procfs_init(vfs_node_t *root) {
    if (!root) return NULL;
    vfs_node_t *proc = ramfs_create_dir(root, "proc");
    if (!proc) {
        kprintf("[PROCFS] failed to create /proc\n");
        return NULL;
    }
    proc_add_file(proc, "meminfo",  gen_meminfo);
    proc_add_file(proc, "uptime",   gen_uptime);
    proc_add_file(proc, "memleaks", gen_memleaks);
    proc_add_file(proc, "version",  gen_version);
    kprintf("[PROCFS] mounted /proc (meminfo, uptime, memleaks, version)\n");
    return proc;
}