#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_EXT2_SUPERBLOCK_SIZE 1024U
#define FUZZ_EXT2_SECTOR_BUFFER_SIZE 8192U

extern uint8_t sector_buf[];

int ext2_init(void);
int ext2_mount(uint32_t start_sector);
void fuzz_disk_reset(void);
int fuzz_disk_write(uint64_t offset, const void *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    size_t copy_size;
    int realistic_disk;
    int mount_result;

    if (!data) return 0;
    realistic_disk = getenv("FUZZ_EXT2_REALISTIC") != NULL;
    copy_size = size < FUZZ_EXT2_SUPERBLOCK_SIZE ? size : FUZZ_EXT2_SUPERBLOCK_SIZE;

    memset(sector_buf, 0, FUZZ_EXT2_SECTOR_BUFFER_SIZE);
    fuzz_disk_reset();
    if (copy_size) {
        (void)fuzz_disk_write(1024, data, copy_size);
        if (!realistic_disk) {
            memcpy(sector_buf + 1024, data, copy_size);
        }
    }

    (void)ext2_init();
    mount_result = ext2_mount(0);
    if (realistic_disk) {
        fprintf(stderr, "ext2_mount returned %d\n", mount_result);
    }
    return 0;
}
