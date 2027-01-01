#include "avscan.h"
#include "audit.h"
#include "../include/errno.h"
#include "../include/spinlock.h"
#include "../lib/crypto.h"
#include "../lib/sha256.h"
#include "../lib/string.h"

typedef struct {
    uint8_t e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed)) av_elf64_ehdr_t;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} __attribute__((packed)) av_elf64_phdr_t;

static spinlock_t av_lock = SPINLOCK_INIT;
static uint8_t av_blocklist[AV_MAX_BLOCKLIST][SHA256_DIGEST_SIZE];
static uint32_t av_block_count = 0;

void av_init(void) {
    uint64_t flags = spin_lock_irqsave(&av_lock);
    memset(av_blocklist, 0, sizeof(av_blocklist));
    av_block_count = 0;
    spin_unlock_irqrestore(&av_lock, flags);
}

int av_add_block_hash(const uint8_t hash[32]) {
    if (!hash) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&av_lock);
    if (av_block_count >= AV_MAX_BLOCKLIST) {
        spin_unlock_irqrestore(&av_lock, flags);
        return -ENOSPC;
    }
    memcpy(av_blocklist[av_block_count++], hash, SHA256_DIGEST_SIZE);
    spin_unlock_irqrestore(&av_lock, flags);
    return 0;
}

int av_scan_elf(const uint8_t *data, size_t len, const char *name) {
    if (!data || len < sizeof(av_elf64_ehdr_t)) return -EINVAL;

    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256(data, len, digest);

    uint64_t flags = spin_lock_irqsave(&av_lock);
    for (uint32_t i = 0; i < av_block_count; i++) {
        if (crypto_consttime_eq(digest, av_blocklist[i], SHA256_DIGEST_SIZE)) {
            spin_unlock_irqrestore(&av_lock, flags);
            audit_log(0, 0, AUDIT_PERM_DENY, -EACCES, name ? name : "av_hash");
            return -EACCES;
        }
    }
    spin_unlock_irqrestore(&av_lock, flags);

    /* Heuristic: reject ELF binaries with writable+executable (PF_W|PF_X) PT_LOAD */
    const av_elf64_ehdr_t *eh = (const av_elf64_ehdr_t *)data;
    if (eh->e_ident[0] == 0x7F && eh->e_ident[1] == 'E' &&
        eh->e_ident[2] == 'L' && eh->e_ident[3] == 'F' &&
        eh->e_phoff > 0 && eh->e_phentsize >= sizeof(av_elf64_phdr_t) &&
        eh->e_phoff + (uint64_t)eh->e_phnum * eh->e_phentsize <= len) {
        for (uint16_t i = 0; i < eh->e_phnum; i++) {
            const av_elf64_phdr_t *ph = (const av_elf64_phdr_t *)(
                data + eh->e_phoff + (uint64_t)i * eh->e_phentsize);
            if (ph->p_type == 1U && (ph->p_flags & 0x3U) == 0x3U) {
                audit_log(0, 0, AUDIT_PERM_DENY, -EACCES, name ? name : "av_wx");
                return -EACCES;
            }
        }
    }
    return 0;
}
