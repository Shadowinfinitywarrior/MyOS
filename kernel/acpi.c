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
    if (hdr->length > 4096 && hdr->length < 1024 * 1024) {
        hdr = (acpi_sdt_header_t *)paging_map_mmio(phys, hdr->length);
    }
    return hdr;
}

void *acpi_find_table(const char *sig) {
    if (xsdt) {
        uint32_t entries = (xsdt->header.length - sizeof(acpi_sdt_header_t)) / 8;
        for (uint32_t i = 0; i < entries; i++) {
            acpi_sdt_header_t *hdr = acpi_map_sdt(xsdt->entries[i]);
            if (hdr && memcmp(hdr->signature, sig, 4) == 0) {
                if (acpi_checksum(hdr, hdr->length) == 0) return hdr;
            }
        }
    }
    if (rsdt) {
        uint32_t entries = (rsdt->header.length - sizeof(acpi_sdt_header_t)) / 4;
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
        uint64_t dsdt_phys = (uint64_t)fadt->dsdt;
        if (dsdt_phys) {
            acpi_sdt_header_t *dsdt = acpi_map_sdt(dsdt_phys);
            if (dsdt && dsdt->length > sizeof(acpi_sdt_header_t)) {
                const uint8_t *aml = (const uint8_t *)dsdt + sizeof(acpi_sdt_header_t);
                uint32_t aml_len = dsdt->length - (uint32_t)sizeof(acpi_sdt_header_t);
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
        }
        kprintf("[ACPI] Power devices: Battery(PNP0C0A)=%s AC(ACPI0003)=%s\n",
                dsdt_has_battery ? "yes" : "no",
                dsdt_has_ac_adapter ? "yes" : "no");
    }
    madt = (acpi_madt_t *)acpi_find_table("APIC");
    if (madt) {
        kprintf("[ACPI] MADT found\n");
        uint8_t *ptr = madt->entries;
        uint8_t *end = (uint8_t *)madt + madt->header.length;
        while (ptr < end) {
            uint8_t type = ptr[0];
            uint8_t length = ptr[1];
            if (length == 0) break;
            if (type == MADT_LOCAL_APIC) {
                madt_local_apic_t *lapic = (madt_local_apic_t *)ptr;
                if (lapic->flags & 1) num_cpus++;
            } else if (type == MADT_IOAPIC) {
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
    acpi_rsdp_t *rsdp_ptr = (acpi_rsdp_t *)(uintptr_t)rsdp_phys;
    /* Validate RSDP signature */
    if (memcmp(rsdp_ptr->signature, "RSD PTR ", 8) != 0) {
        kprintf("[ACPI] Invalid RSDP signature at 0x%lx, falling back to search\n", rsdp_phys);
        acpi_init();
        return;
    }
    /* Validate checksum (20 bytes for ACPI 1.0, full length for 2.0+) */
    uint32_t checksum_len = (rsdp_ptr->revision >= 2) ? rsdp_ptr->length : 20;
    if (acpi_checksum(rsdp_ptr, checksum_len) != 0) {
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

static int aml_decode_int(const uint8_t *p, uint32_t rem, uint64_t *val) {
    if (rem == 0) return -1;
    switch (p[0]) {
        case 0x00: *val = 0; return 1; /* ZeroOp */
        case 0x01: *val = 1; return 1; /* OneOp */
        case 0x0A: if (rem < 2) return -1; *val = p[1]; return 2; /* BytePrefix */
        case 0x0B: if (rem < 3) return -1; *val = (uint16_t)p[1] | ((uint16_t)p[2] << 8); return 3; /* WordPrefix */
        case 0x0C: if (rem < 5) return -1;
            *val = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 24);
            return 5; /* DWordPrefix */
        case 0x0E: if (rem < 9) return -1; {
            uint64_t v = 0;
            for (int i = 0; i < 8; i++) v |= ((uint64_t)p[1 + i]) << (i * 8);
            *val = v;
            return 9; /* QWordPrefix */
        }
        default: return -1;
    }
}

int acpi_aml_eval_int(const char *name4, uint64_t *out) {
    if (!name4 || !out || !fadt || !fadt->dsdt) return -1;
    acpi_sdt_header_t *dsdt = (acpi_sdt_header_t *)(uintptr_t)fadt->dsdt;
    if (memcmp(dsdt->signature, "DSDT", 4) != 0 || dsdt->length <= sizeof(acpi_sdt_header_t)) {
        return -1;
    }
    const uint8_t *aml = (const uint8_t *)dsdt + sizeof(acpi_sdt_header_t);
    uint32_t len = dsdt->length - (uint32_t)sizeof(acpi_sdt_header_t);
    for (uint32_t i = 0; i + 6 <= len; i++) {
        if (aml[i] == 0x08 && memcmp(&aml[i + 1], name4, 4) == 0) {
            if (aml_decode_int(&aml[i + 5], len - (i + 5), out) > 0) {
                return 0;
            }
        }
    }
    return -1;
}

int acpi_aml_scan_dsdt(void) {
    if (!fadt || !fadt->dsdt) return 0;
    acpi_sdt_header_t *dsdt = (acpi_sdt_header_t *)(uintptr_t)fadt->dsdt;
    if (memcmp(dsdt->signature, "DSDT", 4) != 0 || dsdt->length <= sizeof(acpi_sdt_header_t)) {
        return 0;
    }
    const uint8_t *aml = (const uint8_t *)dsdt + sizeof(acpi_sdt_header_t);
    uint32_t len = dsdt->length - (uint32_t)sizeof(acpi_sdt_header_t);
    int devices = 0, names = 0;
    for (uint32_t i = 0; i + 2 <= len; i++) {
        if (aml[i] == 0x5B && aml[i + 1] == 0x82) devices++; /* DeviceOp */
        else if (aml[i] == 0x08) names++;                    /* NameOp */
    }
    kprintf("[ACPI-AML] DSDT parsed (%u bytes): %d DeviceOp(s), %d NameOp(s)\n",
            len, devices, names);
    return devices;
}
