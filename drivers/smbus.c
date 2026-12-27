#include "smbus.h"
#include "pci.h"
#include "driver.h"
#include "../include/system.h"
#include "../lib/printf.h"

#define SMBHSTSTS  0x00
#define SMBHSTCNT  0x02
#define SMBHSTCMD  0x03
#define SMBHSTADD  0x04
#define SMBHSTDAT0 0x05

static uint16_t smbus_io_base = 0;
static int smbus_ready = 0;

int smbus_init(void) {
    smbus_ready = 0;
    smbus_io_base = 0;
    for (int i = 0; i < pci_device_count(); i++) {
        const pci_device_t *d = pci_get_device(i);
        if (!d) continue;
        if (d->class_code == 0x0C && d->subclass == 0x05) {
            uint32_t bar4 = pci_read_cfg(d->loc.bus, d->loc.slot, d->loc.func, 0x20);
            uint16_t io = (uint16_t)(bar4 & 0xFFE0U);
            if (io == 0) {
                /* Intel PIIX4/ICH SMBus alternate base at cfg 0x90 */
                bar4 = pci_read_cfg(d->loc.bus, d->loc.slot, d->loc.func, 0x90);
                io = (uint16_t)(bar4 & 0xFFE0U);
            }
            if (io != 0) {
                /* Enable I/O space (Command bit 0) and SMBus Host (cfg 0x40 bit 0) */
                uint16_t cmd = pci_read_cfg16(d->loc.bus, d->loc.slot, d->loc.func, 0x04);
                pci_write_cfg(d->loc.bus, d->loc.slot, d->loc.func, 0x04, cmd | 1U);
                uint8_t hcfg = pci_read_cfg8(d->loc.bus, d->loc.slot, d->loc.func, 0x40);
                pci_write_cfg(d->loc.bus, d->loc.slot, d->loc.func, 0x40, hcfg | 1U);
                smbus_io_base = io;
                smbus_ready = 1;
                driver_register("smbus", "bus", "ready", "PCI SMBus Host Controller");
                kprintf("[SMBUS] Controller %02x:%02x.%u at I/O 0x%x\n",
                        d->loc.bus, d->loc.slot, d->loc.func, io);
                return 0;
            }
        }
    }
    driver_register("smbus", "bus", "none", "No PCI SMBus controller attached");
    return -1;
}

int smbus_is_present(void) { return smbus_ready; }

static int smbus_wait_idle(void) {
    for (int i = 0; i < 10000; i++) {
        uint8_t st = inb(smbus_io_base + SMBHSTSTS);
        if (!(st & 0x01U)) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}

int smbus_read_byte_data(uint8_t dev_addr, uint8_t reg, uint8_t *out) {
    if (!smbus_ready || !out) return -1;
    outb(smbus_io_base + SMBHSTSTS, 0xFF);
    if (smbus_wait_idle() != 0) return -1;

    outb(smbus_io_base + SMBHSTADD, (uint8_t)((dev_addr << 1) | 1U));
    outb(smbus_io_base + SMBHSTCMD, reg);
    outb(smbus_io_base + SMBHSTCNT, 0x48); /* Byte Data Read + Start */

    for (int i = 0; i < 10000; i++) {
        uint8_t st = inb(smbus_io_base + SMBHSTSTS);
        if (st & 0x1CU) return -1; /* error bits */
        if (st & 0x02U) {          /* INTR (complete) */
            *out = inb(smbus_io_base + SMBHSTDAT0);
            outb(smbus_io_base + SMBHSTSTS, 0xFF);
            return 0;
        }
        __asm__ volatile("pause");
    }
    return -1;
}

int smbus_write_byte_data(uint8_t dev_addr, uint8_t reg, uint8_t val) {
    if (!smbus_ready) return -1;
    outb(smbus_io_base + SMBHSTSTS, 0xFF);
    if (smbus_wait_idle() != 0) return -1;

    outb(smbus_io_base + SMBHSTADD, (uint8_t)(dev_addr << 1));
    outb(smbus_io_base + SMBHSTCMD, reg);
    outb(smbus_io_base + SMBHSTDAT0, val);
    outb(smbus_io_base + SMBHSTCNT, 0x48); /* Byte Data Write + Start */

    for (int i = 0; i < 10000; i++) {
        uint8_t st = inb(smbus_io_base + SMBHSTSTS);
        if (st & 0x1CU) return -1;
        if (st & 0x02U) {
            outb(smbus_io_base + SMBHSTSTS, 0xFF);
            return 0;
        }
        __asm__ volatile("pause");
    }
    return -1;
}
