#include "i2c.h"
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../lib/printf.h"

#define DW_IC_DATA_CMD 0x10U
#define DW_IC_STATUS   0x70U

static i2c_bus_t bus;
static volatile uint32_t *i2c_mmio = NULL;

int i2c_init(void) {
    bus.base_io = 0;
    bus.speed_hz = 100000;
    i2c_mmio = NULL;

    for (int i = 0; i < pci_device_count(); i++) {
        const pci_device_t *d = pci_get_device(i);
        if (!d) continue;
        if (d->class_code == 0x0C && d->subclass == 0x80) {
            uint64_t bar0 = pci_get_bar64(d->loc.bus, d->loc.slot, d->loc.func, 0);
            if (bar0) {
                paging_map(bar0, bar0, PAGE_PRESENT | PAGE_WRITE | PAGE_NOCACHE);
                i2c_mmio = (volatile uint32_t *)(uintptr_t)bar0;
                driver_register("i2c", "bus", "ready", "DesignWare/LPSS I2C Bus Controller");
                kprintf("[I2C] Controller at MMIO 0x%llx (100 kHz)\n", (unsigned long long)bar0);
                return 0;
            }
        }
    }
    driver_register("i2c", "bus", "none", "No LPSS/DesignWare I2C controller attached");
    return 0;
}

int i2c_write(uint8_t dev_addr, uint8_t *buf, size_t len) {
    (void)dev_addr;
    if (!i2c_mmio || !buf || len == 0) return -1;
    for (size_t i = 0; i < len; i++) {
        uint32_t cmd = (uint32_t)buf[i] | ((i + 1 == len) ? (1U << 9) : 0U);
        i2c_mmio[DW_IC_DATA_CMD / 4] = cmd;
    }
    return 0;
}

int i2c_read(uint8_t dev_addr, uint8_t *buf, size_t len) {
    (void)dev_addr;
    if (!i2c_mmio || !buf || len == 0) return -1;
    for (size_t i = 0; i < len; i++) {
        uint32_t cmd = (1U << 8) | ((i + 1 == len) ? (1U << 9) : 0U);
        i2c_mmio[DW_IC_DATA_CMD / 4] = cmd;
        for (int t = 0; t < 1000; t++) {
            if (i2c_mmio[DW_IC_STATUS / 4] & (1U << 3)) break;
        }
        buf[i] = (uint8_t)(i2c_mmio[DW_IC_DATA_CMD / 4] & 0xFFU);
    }
    return 0;
}
