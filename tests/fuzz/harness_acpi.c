#define _GNU_SOURCE

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>

#define FUZZ_ACPI_REGION_BASE ((void *)(uintptr_t)0x000e0000)
#define FUZZ_ACPI_REGION_SIZE 0x00008000
#define FUZZ_ACPI_PAGE_SIZE 4096
#define FUZZ_ACPI_RSDP ((uint8_t *)FUZZ_ACPI_REGION_BASE)
#define FUZZ_ACPI_XSDT ((uint8_t *)FUZZ_ACPI_REGION_BASE + 0x2000)
#define FUZZ_ACPI_RSDT ((uint8_t *)FUZZ_ACPI_REGION_BASE + 0x4000)
#define FUZZ_ACPI_CHILD ((uint8_t *)FUZZ_ACPI_REGION_BASE + 0x6000)

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE MAP_FIXED
#endif

extern void *rsdp;
extern void *rsdt;
extern void *xsdt;
extern void *fadt;
extern void *madt;
extern int num_cpus;
extern uint32_t ioapic_address;

void acpi_init(void);
void *acpi_find_table(const char *signature);

static struct sigaction previous_segv;
static int segv_handler_installed;
static int acpi_region_ready;

static void write_u32_le(uint8_t *dst, uint32_t value) {
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static void write_u64_le(uint8_t *dst, uint64_t value) {
    write_u32_le(dst, (uint32_t)value);
    write_u32_le(dst + 4, (uint32_t)(value >> 32));
}

static uint8_t checksum8(const uint8_t *data, size_t size) {
    uint8_t sum = 0;
    size_t i;

    for (i = 0; i < size; i++) sum = (uint8_t)(sum + data[i]);
    return sum;
}

static void chain_previous_segv(int signal_number, siginfo_t *info, void *context) {
    if (previous_segv.sa_flags & SA_SIGINFO) {
        previous_segv.sa_sigaction(signal_number, info, context);
    } else if (previous_segv.sa_handler != SIG_DFL &&
               previous_segv.sa_handler != SIG_IGN) {
        previous_segv.sa_handler(signal_number);
    }

    {
        struct sigaction default_action;
        memset(&default_action, 0, sizeof(default_action));
        default_action.sa_handler = SIG_DFL;
        sigaction(signal_number, &default_action, NULL);
        raise(signal_number);
    }
}

static void acpi_segv_handler(int signal_number, siginfo_t *info, void *context) {
    static const uint8_t ebda_instruction[8] = {
        0x0f, 0xb7, 0x1c, 0x25, 0x0e, 0x04, 0x00, 0x00
    };

    if (signal_number == SIGSEGV && info &&
        info->si_addr == (void *)(uintptr_t)0x040e && context) {
        ucontext_t *ucontext = (ucontext_t *)context;
        const uint8_t *rip = (const uint8_t *)ucontext->uc_mcontext.gregs[REG_RIP];
        if (memcmp(rip, ebda_instruction, sizeof(ebda_instruction)) == 0) {
            ucontext->uc_mcontext.gregs[REG_RBX] = 0xe000;
            ucontext->uc_mcontext.gregs[REG_RIP] += sizeof(ebda_instruction);
            return;
        }
    }

    chain_previous_segv(signal_number, info, context);
}

static int install_segv_handler(void) {
    struct sigaction action;

    if (segv_handler_installed) return 0;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = acpi_segv_handler;
    action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGSEGV, &action, &previous_segv) != 0) return -1;
    segv_handler_installed = 1;
    return 0;
}

static int map_acpi_region(void) {
    void *mapping;
    static const size_t guard_offsets[] = {0x1000, 0x3000, 0x5000, 0x7000};
    size_t i;

    if (acpi_region_ready) return 0;
    mapping = mmap(FUZZ_ACPI_REGION_BASE, FUZZ_ACPI_REGION_SIZE,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                    -1, 0);
    if (mapping == MAP_FAILED) return -1;

    for (i = 0; i < sizeof(guard_offsets) / sizeof(guard_offsets[0]); i++) {
        void *guard = (uint8_t *)mapping + guard_offsets[i];
        if (mprotect(guard, FUZZ_ACPI_PAGE_SIZE, PROT_NONE) != 0) return -1;
    }

    acpi_region_ready = 1;
    return 0;
}

static void reset_acpi_state(void) {
    rsdp = NULL;
    rsdt = NULL;
    xsdt = NULL;
    fadt = NULL;
    madt = NULL;
    num_cpus = 0;
    ioapic_address = 0;
}

static void build_default_child(void) {
    uint8_t *child = FUZZ_ACPI_CHILD;
    size_t i;

    memset(child, 0, FUZZ_ACPI_PAGE_SIZE);
    memcpy(child, "FACP", 4);
    write_u32_le(child + 4, 244);
    child[5] = 1;
    memcpy(child + 8, "MYOS  ", 6);
    memcpy(child + 14, "FUZZ    ", 8);
    write_u32_le(child + 22, 1);
    write_u32_le(child + 26, 1);
    write_u32_le(child + 30, 1);
    child[7] = (uint8_t)(0u - checksum8(child, 244));
    for (i = 0; i < FUZZ_ACPI_PAGE_SIZE; i++) child[i] = child[i];
}

static void copy_child_from_input(const uint8_t *input, size_t size) {
    size_t copy_size;

    if (size <= 256) {
        build_default_child();
        return;
    }

    copy_size = size - 256;
    if (copy_size > 256) copy_size = 256;
    memset(FUZZ_ACPI_CHILD, 0, FUZZ_ACPI_PAGE_SIZE);
    memcpy(FUZZ_ACPI_CHILD, input + 256, copy_size);
}

static void prepare_root(const uint8_t *input, size_t size, int is_64_bit) {
    uint8_t *root = is_64_bit ? FUZZ_ACPI_XSDT : FUZZ_ACPI_RSDT;
    const char *signature = is_64_bit ? "XSDT" : "RSDT";
    size_t copy_size = size < FUZZ_ACPI_PAGE_SIZE ? size : FUZZ_ACPI_PAGE_SIZE;
    size_t entries_start = is_64_bit ? 44 : 40;

    memset(root, 0, FUZZ_ACPI_PAGE_SIZE);
    if (copy_size) memcpy(root, input, copy_size);
    memcpy(root, signature, 4);

    memset(root + entries_start, 0, FUZZ_ACPI_PAGE_SIZE - entries_start);
    if (is_64_bit) {
        write_u64_le(root + 36, (uint64_t)(uintptr_t)FUZZ_ACPI_CHILD);
    } else {
        write_u32_le(root + 36, (uint32_t)(uintptr_t)FUZZ_ACPI_CHILD);
    }
}

static void prepare_synthetic_root(int is_64_bit) {
    uint8_t *root = is_64_bit ? FUZZ_ACPI_XSDT : FUZZ_ACPI_RSDT;
    const char *signature = is_64_bit ? "XSDT" : "RSDT";

    memset(root, 0, FUZZ_ACPI_PAGE_SIZE);
    memcpy(root, signature, 4);
    write_u32_le(root + 4, 36);
    root[5] = 1;
    memcpy(root + 8, "MYOS  ", 6);
    memcpy(root + 14, "FUZZ    ", 8);
    write_u32_le(root + 22, 1);
    write_u32_le(root + 26, 1);
    write_u32_le(root + 30, 1);
    root[7] = (uint8_t)(0u - checksum8(root, 36));
}

static void build_valid_rsdp(uint8_t *root, int is_64_bit) {
    memset(FUZZ_ACPI_RSDP, 0, FUZZ_ACPI_PAGE_SIZE);
    memcpy(FUZZ_ACPI_RSDP, "RSD PTR ", 8);
    memcpy(FUZZ_ACPI_RSDP + 9, "MYOS  ", 6);
    FUZZ_ACPI_RSDP[15] = is_64_bit ? 2 : 1;
    if (is_64_bit) {
        write_u64_le(FUZZ_ACPI_RSDP + 24, (uint64_t)(uintptr_t)root);
    } else {
        write_u32_le(FUZZ_ACPI_RSDP + 16, (uint32_t)(uintptr_t)root);
    }
    write_u32_le(FUZZ_ACPI_RSDP + 20, 36);
    FUZZ_ACPI_RSDP[8] = (uint8_t)(0u - checksum8(FUZZ_ACPI_RSDP, 20));
    FUZZ_ACPI_RSDP[32] = (uint8_t)(0u - checksum8(FUZZ_ACPI_RSDP, 32));
}

static void prepare_rsdp_from_input(const uint8_t *input, size_t size) {
    size_t copy_size = size < 36 ? size : 36;
    int original_checksum_valid;
    uint8_t revision;
    int is_64_bit;

    memset(FUZZ_ACPI_RSDP, 0, FUZZ_ACPI_PAGE_SIZE);
    if (copy_size) memcpy(FUZZ_ACPI_RSDP, input, copy_size);
    memcpy(FUZZ_ACPI_RSDP, "RSD PTR ", 8);

    original_checksum_valid = size >= 20 && checksum8(input, 20) == 0;
    revision = size > 15 ? input[15] : 0;
    is_64_bit = revision >= 2;
    if (is_64_bit) {
        write_u64_le(FUZZ_ACPI_RSDP + 24, (uint64_t)(uintptr_t)FUZZ_ACPI_XSDT);
        write_u32_le(FUZZ_ACPI_RSDP + 16, 0);
    } else {
        write_u32_le(FUZZ_ACPI_RSDP + 16, (uint32_t)(uintptr_t)FUZZ_ACPI_RSDT);
        write_u64_le(FUZZ_ACPI_RSDP + 24, 0);
    }

    if (original_checksum_valid) {
        FUZZ_ACPI_RSDP[8] = (uint8_t)(0u - checksum8(FUZZ_ACPI_RSDP, 20));
        FUZZ_ACPI_RSDP[32] = (uint8_t)(0u - checksum8(FUZZ_ACPI_RSDP, 32));
    }

    prepare_synthetic_root(is_64_bit);
}

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    return map_acpi_region() == 0 ? 0 : 1;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int is_64_bit;
    int is_rsdp;

    if (!data || size == 0) return 0;
    if (map_acpi_region() != 0) return 0;
    if (install_segv_handler() != 0) return 0;
    reset_acpi_state();

    is_rsdp = size >= 8 && memcmp(data, "RSD PTR ", 8) == 0;
    if (is_rsdp) {
        prepare_rsdp_from_input(data, size);
        build_default_child();
    } else {
        is_64_bit = !(size >= 4 && memcmp(data, "RSDT", 4) == 0);
        prepare_root(data, size, is_64_bit);
        build_valid_rsdp(is_64_bit ? FUZZ_ACPI_XSDT : FUZZ_ACPI_RSDT, is_64_bit);
        copy_child_from_input(data, size);
    }

    acpi_init();
    (void)acpi_find_table("FACP");
    (void)acpi_find_table("APIC");
    (void)acpi_find_table("HPET");
    (void)acpi_find_table("MCFG");
    return 0;
}
