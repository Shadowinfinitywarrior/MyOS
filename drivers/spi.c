#include "spi.h"
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../lib/printf.h"

#define SPI_SSSR 0x08U
#define SPI_SSDR 0x10U

static spi_bus_t bus;
static volatile uint32_t *spi_mmio = NULL;

int spi_init(void) {
    bus.base_io = 0;
    bus.speed_hz = 1000000;
    bus.mode = 0;
    spi_mmio = NULL;

    for (int i = 0; i < pci_device_count(); i++) {
        const pci_device_t *d = pci_get_device(i);
        if (!d) continue;
        if (d->class_code == 0x0C && d->subclass == 0x80 && d->progif == 0x01) {
            uint64_t bar0 = pci_get_bar64(d->loc.bus, d->loc.slot, d->loc.func, 0);
            if (bar0) {
                paging_map(bar0, bar0, PAGE_PRESENT | PAGE_WRITE | PAGE_NOCACHE);
                spi_mmio = (volatile uint32_t *)(uintptr_t)bar0;
                driver_register("spi", "bus", "ready", "LPSS/GSPI Controller");
                kprintf("[SPI] Controller at MMIO 0x%llx (1 MHz)\n", (unsigned long long)bar0);
                return 0;
            }
        }
    }
    driver_register("spi", "bus", "none", "No SPI controller attached");
    return 0;
}

int spi_transfer(uint8_t *tx, uint8_t *rx, size_t len) {
    if (!spi_mmio || len == 0) return -1;
    for (size_t i = 0; i < len; i++) {
        for (int t = 0; t < 1000; t++) {
            if (spi_mmio[SPI_SSSR / 4] & (1U << 2)) break;
        }
        spi_mmio[SPI_SSDR / 4] = tx ? (uint32_t)tx[i] : 0xFFU;
        for (int t = 0; t < 1000; t++) {
            if (spi_mmio[SPI_SSSR / 4] & (1U << 3)) break;
        }
        uint32_t v = spi_mmio[SPI_SSDR / 4];
        if (rx) rx[i] = (uint8_t)(v & 0xFFU);
    }
    return 0;
}
