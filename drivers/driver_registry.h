/*
 * Modular Driver Registry Interface
 * 
 * Provides a unified interface for driver registration and discovery,
 * supporting matching by PCI Vendor:Device ID and PCI Class/Subclass/Prog-IF.
 */

#ifndef DRIVER_REGISTRY_H
#define DRIVER_REGISTRY_H

#include "../include/types.h"

/* PCI device identifiers */
typedef struct {
    uint16_t vendor;
    uint16_t device;
    uint8_t class;
    uint8_t subclass;
    uint8_t prog_if;
} pci_id_t;

/* Driver category */
typedef enum {
    DRV_CAT_STORAGE,    /* Block devices */
    DRV_CAT_NETWORK,    /* Network adapters */
    DRV_CAT_INPUT,      /* Keyboards, mice, touchscreens */
    DRV_CAT_USB,        /* USB controllers */
    DRV_CAT_DISPLAY,    /* Framebuffer, graphics */
    DRV_CAT_AUDIO,      /* Sound cards */
    DRV_CAT_POWER,      /* Power management */
    DRV_CAT_UNKNOWN
} driver_category_t;

/* Driver status */
typedef enum {
    DRV_STATUS_UNBOUND = 0,
    DRV_STATUS_PROBING,
    DRV_STATUS_BOUND,
    DRV_STATUS_ERROR,
    DRV_STATUS_DISABLED
} driver_status_t;

/* Driver info for listing */
typedef struct {
    const char *name;
    const char *description;
    driver_category_t category;
    driver_status_t status;
    pci_id_t pci_id;
    void *probe_data;       /* Optional: block device, network context, etc */
} myos_driver_info_t;

/* Driver registration struct */
typedef struct {
    const char *name;
    const char *description;
    driver_category_t category;
    pci_id_t match_id;      /* Vendor:Device and Class/Subclass/Prog-IF */
    int (*probe)(pci_id_t *id, void *data);
    int (*init)(void);
    int (*remove)(void);
    void *priv;             /* Driver private data */
} myos_driver_t;

/* Compile-time configuration toggles */
#define CONFIG_DRV_VIRTIO_BLK    1
#define CONFIG_DRV_AHCI          1
#define CONFIG_DRV_NVME          1
#define CONFIG_DRV_IDE           1
#define CONFIG_DRV_VIRTIO_NET    1
#define CONFIG_DRV_E1000         1
#define CONFIG_DRV_PS2           1
#define CONFIG_DRV_XHCI          1
#define CONFIG_DRV_GOP           1
#define CONFIG_DRV_BGA           1
#define CONFIG_DRV_AC97          1
#define CONFIG_DRV_HDA           1

/* Driver registry API */
int driver_register(const myos_driver_t *drv);
int driver_unregister(const char *name);
myos_driver_t *driver_find_by_pci(pci_id_t *id);
myos_driver_t *driver_find_by_name(const char *name);
int driver_count(void);
const myos_driver_info_t *driver_get(int index);

/* PCI scan helpers */
int pci_device_count(void);
const pci_id_t *pci_get_device(int index);

/* Storage driver helpers */
typedef struct block_device block_device_t;
block_device_t *driver_get_block_device(int index);

#endif /* DRIVER_REGISTRY_H */