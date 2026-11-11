#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int elf_validate64(const uint8_t *data, uint64_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    uint8_t *copy;
    int valid;

    if (!data || size == 0) return 0;
    copy = (uint8_t *)malloc(size);
    if (!copy) return 0;

    memcpy(copy, data, size);
    valid = elf_validate64(copy, (uint64_t)size);
    free(copy);
    return valid ? 0 : 0;
}
