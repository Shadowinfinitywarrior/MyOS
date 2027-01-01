#include "driver.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"

static myos_driver_info_t g_drivers[DRIVER_MAX];
static int g_driver_count = 0;

static bus_t *bus_head = NULL;
static spinlock_t driver_model_lock = SPINLOCK_INIT;

static void copy_field(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    if (src) {
        for (; i + 1 < cap && src[i]; i++) dst[i] = src[i];
    }
    dst[i] = '\0';
}

void driver_register(const char *name, const char *category,
                     const char *status, const char *description) {
    if (!name || !name[0]) return;
    /* Update existing entry in place to avoid duplicate registrations */
    for (int i = 0; i < g_driver_count; i++) {
        if (strcmp(g_drivers[i].name, name) == 0) {
            copy_field(g_drivers[i].category, sizeof(g_drivers[i].category), category);
            copy_field(g_drivers[i].status, sizeof(g_drivers[i].status), status);
            copy_field(g_drivers[i].description, sizeof(g_drivers[i].description), description);
            return;
        }
    }
    if (g_driver_count >= DRIVER_MAX) return;
    myos_driver_info_t *d = &g_drivers[g_driver_count++];
    copy_field(d->name, sizeof(d->name), name);
    copy_field(d->category, sizeof(d->category), category);
    copy_field(d->status, sizeof(d->status), status);
    copy_field(d->description, sizeof(d->description), description);
}

int driver_count(void) {
    return g_driver_count;
}

const myos_driver_info_t *driver_get(int index) {
    if (index < 0 || index >= g_driver_count) return NULL;
    return &g_drivers[index];
}

int bus_register(bus_t *bus) {
    if (!bus) return -1;
    uint64_t flags = spin_lock_irqsave(&driver_model_lock);
    bus->next = bus_head;
    bus_head = bus;
    spin_unlock_irqrestore(&driver_model_lock, flags);
    kprintf("[BUS] Registered bus subsystem: %s\n", bus->name);
    return 0;
}

int driver_module_register(driver_obj_t *drv) {
    if (!drv) return -1;
    uint64_t flags = spin_lock_irqsave(&driver_model_lock);
    for (bus_t *b = bus_head; b; b = b->next) {
        if (b->bus_type == drv->bus_type) {
            drv->next = b->drivers;
            b->drivers = drv;
            /* Match against already registered devices */
            for (device_t *dev = b->devices; dev; dev = dev->next) {
                if (b->match && b->match(dev, drv)) {
                    if (drv->probe) drv->probe(dev);
                }
            }
            break;
        }
    }
    spin_unlock_irqrestore(&driver_model_lock, flags);
    kprintf("[DRIVER] Registered driver module: %s\n", drv->name);
    return 0;
}

int device_register(device_t *dev) {
    if (!dev) return -1;
    int probe_rc = 0;
    uint64_t flags = spin_lock_irqsave(&driver_model_lock);
    for (bus_t *b = bus_head; b; b = b->next) {
        if (b->bus_type == dev->bus_type) {
            dev->next = b->devices;
            b->devices = dev;
            /* Match against existing drivers */
            for (driver_obj_t *drv = b->drivers; drv; drv = drv->next) {
                if (b->match && b->match(dev, drv)) {
                    if (drv->probe) {
                        probe_rc = drv->probe(dev);
                        if (probe_rc != 0) {
                            kprintf("[DRIVER] probe failed for %s (rc=%d)\n",
                                    dev->name, probe_rc);
                        }
                    }
                    break;
                }
            }
            break;
        }
    }
    spin_unlock_irqrestore(&driver_model_lock, flags);
    return probe_rc;
}

int device_remove(device_t *dev) {
    if (!dev) return -1;
    int rc = 0;
    uint64_t flags = spin_lock_irqsave(&driver_model_lock);
    for (bus_t *b = bus_head; b; b = b->next) {
        if (b->bus_type != dev->bus_type) continue;
        for (driver_obj_t *drv = b->drivers; drv; drv = drv->next) {
            if (b->match && b->match(dev, drv)) {
                if (drv->remove) rc = drv->remove(dev);
                break;
            }
        }
        device_t **pp = &b->devices;
        while (*pp) {
            if (*pp == dev) {
                *pp = dev->next;
                dev->next = NULL;
                break;
            }
            pp = &(*pp)->next;
        }
        break;
    }
    spin_unlock_irqrestore(&driver_model_lock, flags);
    return rc;
}

int device_suspend_all(void) {
    int errs = 0;
    uint64_t flags = spin_lock_irqsave(&driver_model_lock);
    for (bus_t *b = bus_head; b; b = b->next) {
        for (device_t *d = b->devices; d; d = d->next) {
            for (driver_obj_t *drv = b->drivers; drv; drv = drv->next) {
                if (b->match && b->match(d, drv) && drv->suspend) {
                    if (drv->suspend(d) != 0) errs++;
                    break;
                }
            }
        }
    }
    spin_unlock_irqrestore(&driver_model_lock, flags);
    return errs ? -1 : 0;
}

int device_resume_all(void) {
    int errs = 0;
    uint64_t flags = spin_lock_irqsave(&driver_model_lock);
    for (bus_t *b = bus_head; b; b = b->next) {
        for (device_t *d = b->devices; d; d = d->next) {
            for (driver_obj_t *drv = b->drivers; drv; drv = drv->next) {
                if (b->match && b->match(d, drv) && drv->resume) {
                    if (drv->resume(d) != 0) errs++;
                    break;
                }
            }
        }
    }
    spin_unlock_irqrestore(&driver_model_lock, flags);
    return errs ? -1 : 0;
}

void device_hotplug(device_t *dev, int action) {
    if (!dev) return;
    if (action == DEVICE_HOTPLUG_ADD) {
        kprintf("[HOTPLUG] Device added: %s\n", dev->name);
        device_register(dev);
    } else if (action == DEVICE_HOTPLUG_REMOVE) {
        kprintf("[HOTPLUG] Device removed: %s\n", dev->name);
        device_remove(dev);
    }
}

static int platform_bus_match(device_t *dev, driver_obj_t *drv) {
    if (!dev || !drv) return 0;
    if (drv->vendor_id && drv->vendor_id == dev->vendor_id &&
        drv->device_id == dev->device_id) return 1;
    return strcmp(dev->name, drv->name) == 0;
}

static bus_t g_platform_bus = {
    .name = "platform",
    .bus_type = BUS_PLATFORM,
    .enumerate = NULL,
    .match = platform_bus_match,
    .devices = NULL,
    .drivers = NULL,
    .next = NULL
};

void driver_model_init(void) {
    bus_register(&g_platform_bus);
    kprintf("[DRIVER] Driver model & hotplug bus initialized\n");
}

void driver_seed_core(void) {
    driver_register("screen", "display", "ready",
                    "VGA text / framebuffer console output");
    driver_register("keyboard", "input", "ready",
                    "PS/2 keyboard with repeat and modifier support");
    driver_register("mouse", "input", "ready",
                    "PS/2 mouse and touchpad pointer input");
    driver_register("serial", "comm", "ready",
                    "COM1 serial port plus QEMU debug port");
    driver_register("pci", "bus", "ready",
                    "PCI configuration-space access and device scan");
    driver_register("rtc", "time", "ready",
                    "Real-time clock: wall-clock date and time");
    driver_register("timer", "time", "ready",
                    "APIC/PIT timer at 1000 ticks per second");
    driver_register("speaker", "audio", "ready",
                    "PC speaker tones and beeps");
    driver_register("ramfs", "storage", "ready",
                    "In-memory read/write filesystem for /");
}
