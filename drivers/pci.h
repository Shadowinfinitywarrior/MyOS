#ifndef PCI_H
#define PCI_H
#include "../include/system.h"

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA    0xCFC

typedef struct {
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
} pci_loc_t;

typedef struct {
    pci_loc_t loc;
    uint16_t  vendor;
    uint16_t  device;
    uint32_t  bar0;       /* decoded base (32-bit BAR low / low half of 64-bit BAR), flags masked */
    uint64_t  bar0_64;    /* full 64-bit BAR0 address (MMIO or I/O) */
    uint8_t   irq_line;   /* legacy INTx# routing, config offset 0x3C */
} pci_dev_info_t;

typedef struct {
    pci_loc_t loc;
    uint16_t  vendor;
    uint16_t  device;
    uint8_t   class_code;
    uint8_t   subclass;
    uint8_t   progif;
    uint8_t   revision;
    uint8_t   header_type;
    uint32_t  bars[6];
    uint64_t  bars64[6];
    uint8_t   bar_is_io[6];
    uint8_t   irq_line;
} pci_device_t;

uint32_t pci_read_cfg(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
uint8_t  pci_read_cfg8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
uint16_t pci_read_cfg16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void     pci_write_cfg(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value);

/* Scan all 256 config buses for vendor:device. Fills info (bars, irq line)
 * on hit and returns 1; returns 0 if the device is not present. */
int pci_find_device(uint16_t vendor, uint16_t device, pci_dev_info_t *info);

void pci_init(void);
int  pci_device_count(void);
const pci_device_t *pci_get_device(int idx);
int  pci_find_by_class(uint8_t class_code, uint8_t subclass, pci_device_t *out);
int  pci_find_by_class_progif(uint8_t class_code, uint8_t subclass, uint8_t progif, pci_device_t *out);
int  pci_enable_bus_master(uint8_t bus, uint8_t slot, uint8_t func);
uint32_t pci_get_bar(uint8_t bus, uint8_t slot, uint8_t func, int bar_idx);
uint64_t pci_get_bar64(uint8_t bus, uint8_t slot, uint8_t func, int bar_idx);

#endif