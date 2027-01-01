#include "pci_msi.h"
#include "pci.h"
#include "../kernel/paging.h"
#include "../kernel/smp.h"
#include "../lib/printf.h"

int pci_enable_msi(uint8_t bus, uint8_t slot, uint8_t func, uint8_t vector) {
    /* Read Status Register at 0x06 */
    uint16_t status = pci_read_cfg16(bus, slot, func, 0x06);
    if (!(status & (1 << 4))) {
        /* Capabilities list not supported */
        return -1;
    }

    uint8_t cap_ptr = pci_read_cfg8(bus, slot, func, 0x34);
    uint8_t msi_offset = 0;
    while (cap_ptr && cap_ptr < 0xFF) {
        uint8_t cap_id = pci_read_cfg8(bus, slot, func, cap_ptr);
        if (cap_id == PCI_CAP_ID_MSI) {
            msi_offset = cap_ptr;
            break;
        }
        cap_ptr = pci_read_cfg8(bus, slot, func, cap_ptr + 1);
    }

    if (!msi_offset) {
        return -1;
    }

    uint16_t msg_ctrl = pci_read_cfg16(bus, slot, func, msi_offset + 2);
    /* Set MSI enable bit (bit 0) */
    msg_ctrl |= (1 << 0);
    /* 1 vector only (bits 4-6 = 0) */
    msg_ctrl &= ~(7 << 4);

    /* Message Address: APIC base (0xFEE00000) | (APIC_ID << 12) */
    uint32_t apic_id = THIS_CPU()->apic_id;
    uint32_t msg_addr = 0xFEE00000 | (apic_id << 12);
    uint32_t msg_data = vector | (0 << 8) | (0 << 14) | (0 << 15);

    pci_write_cfg(bus, slot, func, msi_offset + 4, msg_addr);
    if (msg_ctrl & (1 << 7)) {
        /* 64-bit MSI address capable */
        pci_write_cfg(bus, slot, func, msi_offset + 8, 0);
        pci_write_cfg(bus, slot, func, msi_offset + 12, msg_data);
    } else {
        pci_write_cfg(bus, slot, func, msi_offset + 8, msg_data);
    }

    /* Write back message control */
    uint32_t ctrl_val = pci_read_cfg(bus, slot, func, msi_offset);
    ctrl_val = (ctrl_val & 0x0000FFFF) | ((uint32_t)msg_ctrl << 16);
    pci_write_cfg(bus, slot, func, msi_offset, ctrl_val);

    /* Disable legacy INTx in Command register (bit 10) */
    uint16_t cmd = pci_read_cfg16(bus, slot, func, 0x04);
    cmd |= (1 << 10);
    uint32_t cmd_reg = pci_read_cfg(bus, slot, func, 0x04);
    cmd_reg = (cmd_reg & 0xFFFF0000) | cmd;
    pci_write_cfg(bus, slot, func, 0x04, cmd_reg);

    kprintf("[PCI-MSI] Enabled MSI on %02x:%02x.%d -> Vector %u (APIC %u)\n",
            bus, slot, func, vector, apic_id);
    return 0;
}

int pci_enable_msix(uint8_t bus, uint8_t slot, uint8_t func, uint16_t entry_idx, uint8_t vector) {
    uint16_t status = pci_read_cfg16(bus, slot, func, 0x06);
    if (!(status & (1 << 4))) return -1;

    uint8_t cap_ptr = pci_read_cfg8(bus, slot, func, 0x34);
    uint8_t msix_off = 0;
    while (cap_ptr && cap_ptr < 0xFF) {
        if (pci_read_cfg8(bus, slot, func, cap_ptr) == PCI_CAP_ID_MSIX) {
            msix_off = cap_ptr;
            break;
        }
        cap_ptr = pci_read_cfg8(bus, slot, func, cap_ptr + 1);
    }
    if (!msix_off) return -1;

    uint16_t msg_ctrl = pci_read_cfg16(bus, slot, func, msix_off + 2);
    uint16_t tbl_size = (uint16_t)((msg_ctrl & 0x7FFU) + 1U);
    if (entry_idx >= tbl_size) return -1;

    uint32_t tbl_info = pci_read_cfg(bus, slot, func, msix_off + 4);
    uint8_t bir = (uint8_t)(tbl_info & 0x7U);
    uint32_t tbl_offset = tbl_info & ~0x7U;
    uint32_t bar_lo = pci_read_cfg(bus, slot, func, 0x10U + bir * 4U);
    if (bar_lo & 1U) return -1; /* I/O BAR unsupported for MSI-X */
    uint64_t bar_base = (uint64_t)(bar_lo & ~0xFULL);
    if ((bar_lo & 0x6U) == 0x4U && bir < 5) {
        bar_base |= ((uint64_t)pci_read_cfg(bus, slot, func, 0x10U + (bir + 1U) * 4U)) << 32;
    }
    uint64_t tbl_phys = bar_base + tbl_offset + (uint64_t)entry_idx * 16ULL;
    uint64_t page = tbl_phys & ~0xFFFULL;
    paging_map(page, page, PAGE_PRESENT | PAGE_WRITE | PAGE_NOCACHE);

    volatile uint32_t *entry = (volatile uint32_t *)(uintptr_t)tbl_phys;
    uint32_t apic_id = THIS_CPU()->apic_id;
    entry[0] = 0xFEE00000U | (apic_id << 12); /* Msg Addr Lo */
    entry[1] = 0;                             /* Msg Addr Hi */
    entry[2] = (uint32_t)vector;              /* Msg Data */
    entry[3] = 0;                             /* Unmask entry */

    /* Set MSI-X Enable (bit 15), clear Function Mask (bit 14) */
    msg_ctrl |= (1U << 15);
    msg_ctrl &= ~(1U << 14);
    uint32_t hdr = pci_read_cfg(bus, slot, func, msix_off);
    pci_write_cfg(bus, slot, func, msix_off, (hdr & 0x0000FFFFU) | ((uint32_t)msg_ctrl << 16));

    /* Disable legacy INTx */
    uint32_t cmd_reg = pci_read_cfg(bus, slot, func, 0x04);
    pci_write_cfg(bus, slot, func, 0x04, cmd_reg | (1U << 10));

    kprintf("[PCI-MSIX] Enabled MSI-X on %02x:%02x.%d entry=%u -> Vector %u\n",
            bus, slot, func, entry_idx, vector);
    return 0;
}
