#ifndef USB_H
#define USB_H
#include "../include/types.h"
#define USB_CLASS_HUB 0x09

typedef struct { uint16_t vid; uint16_t pid; uint8_t class; uint8_t ports; } usb_dev_t;
int usb_init(void);
int usb_probe(usb_dev_t* d);
int usb_hub_probe(usb_dev_t *hub);
#endif
