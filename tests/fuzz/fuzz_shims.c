#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_DISK_BYTES (256U * 1024U)
#define FUZZ_MAX_TRANSFER_SECTORS 16U

typedef struct page_directory page_directory_t;

static uint8_t fuzz_disk[FUZZ_DISK_BYTES];
static uint8_t fuzz_page_directory[16];
static uint64_t fuzz_next_page = 0x100000;

void fuzz_disk_reset(void) {
    memset(fuzz_disk, 0, sizeof(fuzz_disk));
}

int fuzz_disk_write(uint64_t offset, const void *data, size_t size) {
    if (offset > sizeof(fuzz_disk)) return -1;
    if (size > sizeof(fuzz_disk) - (size_t)offset) return -1;
    memcpy(fuzz_disk + (size_t)offset, data, size);
    return 0;
}

void *kmalloc(uint64_t size) {
    return malloc((size_t)size);
}

void *kzalloc(uint64_t size) {
    return calloc((size_t)size, 1);
}

void kfree(void *ptr) {
    free(ptr);
}

void kprintf(const char *fmt, ...) {
    (void)fmt;
}

uint64_t pmm_alloc_page(void) {
    uint64_t page = fuzz_next_page;
    fuzz_next_page += 4096;
    return page;
}

uint64_t pmm_alloc_contiguous(uint32_t pages) {
    uint64_t first = pmm_alloc_page();
    uint32_t i;

    for (i = 1; i < pages; i++) (void)pmm_alloc_page();
    return first;
}

void pmm_free_page(uint64_t phys) {
    (void)phys;
}

void paging_map(uint64_t virt, uint64_t phys, uint64_t flags) {
    (void)virt;
    (void)phys;
    (void)flags;
}

void paging_unmap(uint64_t virt) {
    (void)virt;
}

uint64_t paging_get_physical(uint64_t virt) {
    (void)virt;
    return 0;
}

page_directory_t *paging_get_active(void) {
    return (page_directory_t *)fuzz_page_directory;
}

void paging_switch_directory(page_directory_t *dir) {
    (void)dir;
}

void virtio_blk_init(void) {
}

int virtio_blk_read(uint32_t sector, uint32_t count, void *buf) {
    uint64_t offset = (uint64_t)sector * 512U;
    uint64_t bytes = (uint64_t)count * 512U;

    if (count == 0) return 0;
    if (count > FUZZ_MAX_TRANSFER_SECTORS) return -1;
    if (offset >= sizeof(fuzz_disk)) return -1;
    if (bytes > sizeof(fuzz_disk) - (size_t)offset) return -1;
    memcpy(buf, fuzz_disk + (size_t)offset, (size_t)bytes);
    return 0;
}

int virtio_blk_write(uint32_t sector, uint32_t count, const void *buf) {
    uint64_t offset = (uint64_t)sector * 512U;
    uint64_t bytes = (uint64_t)count * 512U;

    if (count == 0) return 0;
    if (count > FUZZ_MAX_TRANSFER_SECTORS) return -1;
    if (offset >= sizeof(fuzz_disk)) return -1;
    if (bytes > sizeof(fuzz_disk) - (size_t)offset) return -1;
    memcpy(fuzz_disk + (size_t)offset, buf, (size_t)bytes);
    return 0;
}

uint64_t virtio_blk_get_capacity(void) {
    return sizeof(fuzz_disk) / 512U;
}
