#ifndef XHCI_H
#define XHCI_H
#include "../include/system.h"
#include "pci.h"
void xhci_init(uint32_t bar);
void xhci_init_pci(uint64_t bar_phys, const pci_loc_t *loc, uint8_t irq_line);
int xhci_enum_devices(void);
void xhci_poll(void);
bool xhci_is_ready(void);

void xhci_isr(registers_t *regs);
#endif