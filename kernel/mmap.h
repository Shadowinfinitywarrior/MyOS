#ifndef MMAP_H
#define MMAP_H

#include "../include/types.h"
#include "process.h"

#define PROT_NONE   0x0
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4

#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20

#define MAP_FAILED    ((void *)-1)

typedef struct mmap_region {
    uint64_t             start;
    uint64_t             length;
    uint32_t             prot;
    uint32_t             flags;
    int                  fd;
    uint64_t             offset;
    process_t           *owner;   /* regions are per-address-space */
    struct mmap_region  *next;
} mmap_region_t;

void   mmap_init(void);
void  *sys_mmap(process_t *proc, uint64_t addr, uint64_t length,
                uint32_t prot, uint32_t flags, int fd, uint64_t offset);
int    sys_munmap(process_t *proc, uint64_t addr, uint64_t length);
int    sys_mprotect(process_t *proc, uint64_t addr, uint64_t length, uint32_t prot);
void   mmap_cleanup_process(process_t *proc);
void   mmap_clone_process(process_t *src, process_t *dst);
void   mmap_remove_range(process_t *proc, uint64_t start, uint64_t end);

/* Get shmid from file descriptor (used by syscall_mmap) */
int get_shmid_from_fd(process_t *proc, int fd);

#endif
