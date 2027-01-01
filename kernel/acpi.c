#include "acpi.h"
#include "paging.h"
#include "../include/system.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static acpi_rsdp_t *rsdp = NULL;
static acpi_rsdt_t *rsdt = NULL;
static acpi_fadt_t *fadt = NULL;
static acpi_madt_t *madt = NULL;
static acpi_sdt_header_t *acpi_dsdt = NULL;
static bool dsdt_has_battery = false;
static bool dsdt_has_ac_adapter = false;
static int num_cpus = 0;
static uint32_t ioapic_address = 0;

static uint8_t acpi_checksum(void *ptr, uint32_t length) {
    uint8_t sum = 0;
    uint8_t *p = (uint8_t *)ptr;
    for (uint32_t i = 0; i < length; i++) sum += p[i];
    return sum;
}

static acpi_rsdp_t *find_rsdp(void) {
    uint16_t ebda_seg = *(volatile uint16_t *)0x040E;
    uint32_t ebda = (uint32_t)ebda_seg << 4;
    for (uint32_t addr = ebda; addr < ebda + 1024; addr += 16) {
        if (memcmp((void *)addr, "RSD PTR ", 8) == 0) {
            acpi_rsdp_t *c = (acpi_rsdp_t *)addr;
            if (acpi_checksum(c, 20) == 0) return c;
        }
    }
    for (uint32_t addr = 0xE0000; addr < 0x100000; addr += 16) {
        if (memcmp((void *)addr, "RSD PTR ", 8) == 0) {
            acpi_rsdp_t *c = (acpi_rsdp_t *)addr;
            if (acpi_checksum(c, 20) == 0) return c;
        }
    }
    return NULL;
}

static acpi_xsdt_t *xsdt = NULL;

static acpi_sdt_header_t *acpi_map_sdt(uint64_t phys) {
    if (!phys) return NULL;
    acpi_sdt_header_t *hdr = (acpi_sdt_header_t *)paging_map_mmio(phys, 4096);
    if (!hdr) return NULL;
    uint32_t len = hdr->length;
    if (len < sizeof(acpi_sdt_header_t) || len > 4U * 1024U * 1024U) return NULL;
    if (len > 4096U) {
        hdr = (acpi_sdt_header_t *)paging_map_mmio(phys, len);
        if (!hdr) return NULL;
    }
    return hdr;
}

static uint64_t acpi_get_dsdt_phys(void) {
    if (!fadt) return 0;
    /* ACPI 2.0+ FADT stores 64-bit X_DSDT at byte offset 140 (length >= 148). */
    if (fadt->header.length >= 148U) {
        uint64_t x_dsdt = 0;
        memcpy(&x_dsdt, ((const uint8_t *)fadt) + 140U, sizeof(x_dsdt));
        if (x_dsdt != 0ULL) return x_dsdt;
    }
    return (uint64_t)fadt->dsdt;
}

static acpi_sdt_header_t *acpi_get_dsdt(const uint8_t **aml_out, uint32_t *len_out) {
    if (!acpi_dsdt) {
        uint64_t dsdt_phys = acpi_get_dsdt_phys();
        if (!dsdt_phys) return NULL;
        acpi_sdt_header_t *hdr = acpi_map_sdt(dsdt_phys);
        if (!hdr || memcmp(hdr->signature, "DSDT", 4) != 0 ||
            hdr->length <= sizeof(acpi_sdt_header_t)) {
            return NULL;
        }
        acpi_dsdt = hdr;
    }
    if (acpi_dsdt->length <= sizeof(acpi_sdt_header_t)) return NULL;
    if (aml_out) *aml_out = (const uint8_t *)acpi_dsdt + sizeof(acpi_sdt_header_t);
    if (len_out) *len_out = acpi_dsdt->length - (uint32_t)sizeof(acpi_sdt_header_t);
    return acpi_dsdt;
}

void *acpi_find_table(const char *sig) {
    if (!sig) return NULL;
    if (xsdt && xsdt->header.length >= sizeof(acpi_sdt_header_t)) {
        uint32_t entries = (xsdt->header.length - (uint32_t)sizeof(acpi_sdt_header_t)) / 8U;
        for (uint32_t i = 0; i < entries; i++) {
            acpi_sdt_header_t *hdr = acpi_map_sdt(xsdt->entries[i]);
            if (hdr && memcmp(hdr->signature, sig, 4) == 0) {
                if (acpi_checksum(hdr, hdr->length) == 0) return hdr;
            }
        }
    }
    if (rsdt && rsdt->header.length >= sizeof(acpi_sdt_header_t)) {
        uint32_t entries = (rsdt->header.length - (uint32_t)sizeof(acpi_sdt_header_t)) / 4U;
        for (uint32_t i = 0; i < entries; i++) {
            acpi_sdt_header_t *hdr = acpi_map_sdt((uint64_t)rsdt->entries[i]);
            if (hdr && memcmp(hdr->signature, sig, 4) == 0) {
                if (acpi_checksum(hdr, hdr->length) == 0) return hdr;
            }
        }
    }
    return NULL;
}

static void acpi_init_common(acpi_rsdp_t *rsdp_ptr) {
    rsdp = rsdp_ptr;
    rsdt = NULL;
    xsdt = NULL;
    fadt = NULL;
    madt = NULL;
    acpi_dsdt = NULL;
    dsdt_has_battery = false;
    dsdt_has_ac_adapter = false;
    num_cpus = 0;
    ioapic_address = 0;

    if (!rsdp) { kprintf("[ACPI] RSDP not found!\n"); return; }
    char oem_id[7];
    memcpy(oem_id, rsdp->oem_id, 6);
    oem_id[6] = '\0';
    kprintf("[ACPI] RSDP found, OEM: %s, revision: %u\n", oem_id, rsdp->revision);

    if (rsdp->revision >= 2 && rsdp->xsdt_address) {
        xsdt = (acpi_xsdt_t *)acpi_map_sdt(rsdp->xsdt_address);
        kprintf("[ACPI] Using 64-bit XSDT at 0x%lx\n", (unsigned long)rsdp->xsdt_address);
    } else if (rsdp->rsdt_address) {
        rsdt = (acpi_rsdt_t *)acpi_map_sdt((uint64_t)rsdp->rsdt_address);
        kprintf("[ACPI] Using 32-bit RSDT at 0x%x\n", rsdp->rsdt_address);
    }

    fadt = (acpi_fadt_t *)acpi_find_table("FACP");
    if (fadt) {
        kprintf("[ACPI] FADT found (PM profile=%u)\n", fadt->preferred_pm_profile);
        const uint8_t *aml = NULL;
        uint32_t aml_len = 0;
        if (acpi_get_dsdt(&aml, &aml_len)) {
            for (uint32_t i = 0; i + 4 <= aml_len; i++) {
                if (aml[i] == 0x41 && aml[i + 1] == 0xD0 &&
                    aml[i + 2] == 0x0C && aml[i + 3] == 0x0A) {
                    dsdt_has_battery = true;
                }
                if (i + 8 <= aml_len && memcmp(&aml[i], "ACPI0003", 8) == 0) {
                    dsdt_has_ac_adapter = true;
                }
            }
        }
        kprintf("[ACPI] Power devices: Battery(PNP0C0A)=%s AC(ACPI0003)=%s\n",
                dsdt_has_battery ? "yes" : "no",
                dsdt_has_ac_adapter ? "yes" : "no");
    }
    madt = (acpi_madt_t *)acpi_find_table("APIC");
    if (madt && madt->header.length >= sizeof(acpi_madt_t)) {
        kprintf("[ACPI] MADT found\n");
        uint8_t *ptr = madt->entries;
        uint8_t *end = (uint8_t *)madt + madt->header.length;
        while (ptr + 2 <= end) {
            uint8_t type = ptr[0];
            uint8_t length = ptr[1];
            if (length < 2 || (uint32_t)(end - ptr) < length) break;
            if (type == MADT_LOCAL_APIC && length >= sizeof(madt_local_apic_t)) {
                madt_local_apic_t *lapic = (madt_local_apic_t *)ptr;
                if (lapic->flags & 1) num_cpus++;
            } else if (type == MADT_IOAPIC && length >= sizeof(madt_ioapic_t)) {
                madt_ioapic_t *io = (madt_ioapic_t *)ptr;
                ioapic_address = io->ioapic_addr;
            }
            ptr += length;
        }
        kprintf("[ACPI] Detected %u CPU(s)\n", num_cpus);
    }
    if (acpi_find_table("HPET")) kprintf("[ACPI] HPET table present\n");
    if (acpi_find_table("MCFG")) kprintf("[ACPI] PCIe MCFG table present\n");
}

void acpi_init(void) {
    acpi_rsdp_t *rsdp_ptr = find_rsdp();
    acpi_init_common(rsdp_ptr);
}

void acpi_init_with_rsdp(uint64_t rsdp_phys) {
    if (!rsdp_phys) {
        kprintf("[ACPI] No RSDP provided, falling back to search\n");
        acpi_init();
        return;
    }
    acpi_rsdp_t *rsdp_ptr = (acpi_rsdp_t *)paging_map_mmio(rsdp_phys, 4096);
    if (!rsdp_ptr) {
        kprintf("[ACPI] Failed to map RSDP at 0x%lx, falling back to search\n", rsdp_phys);
        acpi_init();
        return;
    }
    /* Validate RSDP signature */
    if (memcmp(rsdp_ptr->signature, "RSD PTR ", 8) != 0) {
        kprintf("[ACPI] Invalid RSDP signature at 0x%lx, falling back to search\n", rsdp_phys);
        acpi_init();
        return;
    }
    /* Validate checksum (20 bytes for ACPI 1.0, full length for 2.0+) */
    uint32_t checksum_len = (rsdp_ptr->revision >= 2) ? rsdp_ptr->length : 20U;
    if (checksum_len < 20U || checksum_len > 4096U ||
        acpi_checksum(rsdp_ptr, checksum_len) != 0) {
        kprintf("[ACPI] RSDP checksum failed at 0x%lx, falling back to search\n", rsdp_phys);
        acpi_init();
        return;
    }
    kprintf("[ACPI] Using RSDP from bootloader at 0x%lx\n", rsdp_phys);
    acpi_init_common(rsdp_ptr);
}

bool acpi_is_present(void) { return rsdp != NULL; }
bool acpi_has_battery(void) { return dsdt_has_battery; }
bool acpi_has_ac_adapter(void) { return dsdt_has_ac_adapter; }
acpi_fadt_t *acpi_get_fadt(void) { return fadt; }
uint8_t acpi_get_pm_profile(void) { return fadt ? fadt->preferred_pm_profile : 0; }

void acpi_shutdown(void) {
    kprintf("[ACPI] Initiating shutdown...\n");
    if (fadt && fadt->smi_command_port && fadt->acpi_enable) {
        outb(fadt->smi_command_port, fadt->acpi_enable);
    }
    outw(0x604, 0x2000);
    hang();
}

void acpi_reboot(void) {
    kprintf("[ACPI] Rebooting...\n");
    uint8_t good = 0x02;
    while (good & 0x02) good = inb(0x64);
    outb(0x64, 0xFE);
    hang();
}

int acpi_get_num_cpus(void) { return num_cpus > 0 ? num_cpus : 1; }
uint32_t acpi_get_ioapic_addr(void) { return ioapic_address; }

static bool aml_is_lead_char(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || c == '_';
}

static bool aml_is_name_char(uint8_t c) {
    return aml_is_lead_char(c) || (c >= '0' && c <= '9');
}

static bool aml_is_nameseg(const uint8_t *p, uint32_t rem) {
    if (!p || rem < 4U) return false;
    return aml_is_lead_char(p[0]) && aml_is_name_char(p[1]) &&
           aml_is_name_char(p[2]) && aml_is_name_char(p[3]);
}

static int aml_decode_pkg_length(const uint8_t *p, uint32_t rem, uint32_t *pkg_len_out) {
    if (!p || rem == 0U || !pkg_len_out) return -1;
    uint8_t lead = p[0];
    uint32_t byte_count = (lead >> 6) & 0x03U;
    uint32_t hdr_len = 1U + byte_count;
    if (rem < hdr_len) return -1;

    uint32_t pkg_len;
    if (byte_count == 0U) {
        pkg_len = lead & 0x3FU;
    } else {
        pkg_len = lead & 0x0FU;
        for (uint32_t i = 0; i < byte_count; i++) {
            pkg_len |= ((uint32_t)p[1U + i]) << (4U + 8U * i);
        }
    }
    if (pkg_len < hdr_len || pkg_len > rem) return -1;
    *pkg_len_out = pkg_len;
    return (int)hdr_len;
}

static int aml_decode_int(const uint8_t *p, uint32_t rem, uint64_t *val) {
    if (!p || rem == 0U || !val) return -1;
    switch (p[0]) {
        case 0x00: *val = 0; return 1; /* ZeroOp */
        case 0x01: *val = 1; return 1; /* OneOp */
        case 0xFF: *val = 0xFFFFFFFFFFFFFFFFULL; return 1; /* OnesOp */
        case 0x0A: if (rem < 2U) return -1; *val = p[1]; return 2; /* BytePrefix */
        case 0x0B: if (rem < 3U) return -1; *val = (uint16_t)p[1] | ((uint16_t)p[2] << 8); return 3; /* WordPrefix */
        case 0x0C: if (rem < 5U) return -1;
            *val = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 24);
            return 5; /* DWordPrefix */
        case 0x0E: if (rem < 9U) return -1; {
            uint64_t v = 0;
            for (int i = 0; i < 8; i++) v |= ((uint64_t)p[1 + i]) << (i * 8);
            *val = v;
            return 9; /* QWordPrefix */
        }
        default: return -1;
    }
}

static int aml_decode_pkg_ints(const uint8_t *p, uint32_t rem,
                               uint32_t *out, int max_items, int *count_out) {
    if (!p || rem < 3U || !out || max_items <= 0) return -1;
    if (p[0] != 0x12) return -1; /* PackageOp */

    uint32_t pkg_len = 0;
    int hdr = aml_decode_pkg_length(p + 1, rem - 1U, &pkg_len);
    if (hdr <= 0) return -1;
    if (pkg_len <= (uint32_t)hdr) return -1;

    uint32_t num_elems = p[1U + (uint32_t)hdr];
    const uint8_t *cur = p + 1U + (uint32_t)hdr + 1U;
    const uint8_t *end = p + 1U + pkg_len;

    int decoded = 0;
    for (uint32_t i = 0; i < num_elems && i < 64U && cur < end; i++) {
        uint64_t val = 0;
        int n = aml_decode_int(cur, (uint32_t)(end - cur), &val);
        if (n <= 0) break; /* Preserve positional indices; stop at strings/ops. */
        if (decoded < max_items) {
            out[decoded] = (uint32_t)val;
            decoded++;
        }
        cur += n;
    }

    if (decoded == 0) return -1;
    if (count_out) *count_out = decoded;
    return 0;
}

static int aml_find_named_pkg_ints(const uint8_t *aml, uint32_t len,
                                   const char *name4,
                                   uint32_t *out, int max_items, int *count_out) {
    for (uint32_t i = 0; i + 6U <= len; i++) {
        if (aml[i] == 0x08 && memcmp(&aml[i + 1U], name4, 4U) == 0) {
            if (aml_decode_pkg_ints(&aml[i + 5U], len - (i + 5U),
                                    out, max_items, count_out) == 0) {
                return 0;
            }
        }
    }
    return -1;
}

int acpi_aml_eval_pkg_ints(const char *name4, uint32_t *out, int max_items, int *count_out) {
    if (count_out) *count_out = 0;
    if (!name4 || !out || max_items <= 0) return -1;
    if (!aml_is_nameseg((const uint8_t *)name4, 4U)) return -1;

    const uint8_t *aml = NULL;
    uint32_t len = 0;
    if (!acpi_get_dsdt(&aml, &len)) return -1;

    /* Pass 1: static NameOp (_BIF/_BST, Package(...)) */
    if (aml_find_named_pkg_ints(aml, len, name4, out, max_items, count_out) == 0) {
        return 0;
    }

    /* Pass 2: MethodOp returning a static Package or single NameSeg package. */
    for (uint32_t i = 0; i + 8U <= len; i++) {
        if (aml[i] != 0x14) continue; /* MethodOp */
        uint32_t pkg_len = 0;
        int hdr = aml_decode_pkg_length(&aml[i + 1U], len - (i + 1U), &pkg_len);
        if (hdr <= 0) continue;
        uint32_t name_off = (uint32_t)hdr;
        /* Need PkgLength + 4-byte NameSeg + 1-byte MethodFlags. */
        if (pkg_len < name_off + 5U) continue;
        if (memcmp(&aml[i + 1U + name_off], name4, 4U) != 0) continue;

        const uint8_t *body = &aml[i + 1U + name_off + 5U];
        uint32_t body_rem = pkg_len - (name_off + 5U);
        if (body_rem >= 2U && body[0] == 0xA4 && body[1] == 0x12) {
            if (aml_decode_pkg_ints(body + 1U, body_rem - 1U,
                                    out, max_items, count_out) == 0) {
                return 0;
            }
        } else if (body_rem == 5U && body[0] == 0xA4 &&
                   aml_is_nameseg(body + 1U, 4U)) {
            if (aml_find_named_pkg_ints(aml, len, (const char *)(body + 1U),
                                        out, max_items, count_out) == 0) {
                return 0;
            }
        }
    }

    return -1;
}

int acpi_aml_eval_int(const char *name4, uint64_t *out) {
    if (!name4 || !out) return -1;
    if (!aml_is_nameseg((const uint8_t *)name4, 4U)) return -1;

    const uint8_t *aml = NULL;
    uint32_t len = 0;
    if (!acpi_get_dsdt(&aml, &len)) return -1;

    /* Pass 1: static NameOp (_PSR, Zero/One/Int) */
    for (uint32_t i = 0; i + 6U <= len; i++) {
        if (aml[i] == 0x08 && memcmp(&aml[i + 1U], name4, 4U) == 0) {
            if (aml_decode_int(&aml[i + 5U], len - (i + 5U), out) > 0) {
                return 0;
            }
        }
    }

    /* Pass 2: MethodOp whose entire body is Return (<int>). */
    for (uint32_t i = 0; i + 8U <= len; i++) {
        if (aml[i] != 0x14) continue; /* MethodOp */
        uint32_t pkg_len = 0;
        int hdr = aml_decode_pkg_length(&aml[i + 1U], len - (i + 1U), &pkg_len);
        if (hdr <= 0) continue;
        uint32_t name_off = (uint32_t)hdr;
        if (pkg_len < name_off + 5U) continue;
        if (memcmp(&aml[i + 1U + name_off], name4, 4U) != 0) continue;

        const uint8_t *body = &aml[i + 1U + name_off + 5U];
        uint32_t body_rem = pkg_len - (name_off + 5U);
        if (body_rem >= 2U && body[0] == 0xA4) {
            int n = aml_decode_int(body + 1U, body_rem - 1U, out);
            if (n > 0 && body_rem == 1U + (uint32_t)n) {
                return 0;
            }
        }
    }

    return -1;
}

int acpi_aml_scan_dsdt(void) {
    const uint8_t *aml = NULL;
    uint32_t len = 0;
    if (!acpi_get_dsdt(&aml, &len)) return 0;
    int devices = 0, names = 0;
    for (uint32_t i = 0; i + 2U <= len; i++) {
        if (aml[i] == 0x5B && aml[i + 1U] == 0x82) devices++; /* DeviceOp */
        else if (aml[i] == 0x08) names++;                     /* NameOp */
    }
    kprintf("[ACPI-AML] DSDT parsed (%u bytes): %d DeviceOp(s), %d NameOp(s)\n",
            len, devices, names);
    return devices;
}
