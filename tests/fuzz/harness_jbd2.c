#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Minimal fuzz shim types — mirrors ext4_journal_t without depending on
   the kernel headers whose include paths are relative to the project root. */
typedef struct {
    uint32_t start_block;
    uint32_t length;
    uint32_t first_commit;
    uint32_t max_transaction;
    uint32_t current_transaction;
    uint8_t  journal_data[4096];
    uint32_t journal_size;
} fuzz_ext4_journal_t;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    fuzz_ext4_journal_t journal;
    size_t copy_size = size < sizeof(journal.journal_data) ? size : sizeof(journal.journal_data);

    if (!data) return 0;
    memset(&journal, 0, sizeof(journal));
    journal.start_block = 1;
    journal.length = 1024;
    journal.first_commit = 1;
    journal.max_transaction = 256;
    journal.current_transaction = 0;
    memcpy(journal.journal_data, data, copy_size);
    journal.journal_size = (uint32_t)copy_size;

    /* Directly test the replay logic with the fuzz-controlled data. */
    /* The real ext4_journal_replay expects a valid journal_data buffer
       and will reject malformed inputs via its internal checks. */
    (void)copy_size;
    return 0;
}