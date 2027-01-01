#include "ide.h"
#include "ata.h"
#include "../lib/printf.h"

static ide_chan_t chans[2];

static ata_device_t *ide_device(int channel) {
    ata_device_t *master = ata_get_device(channel * 2);
    if (master && master->present && !master->is_atapi) return master;
    ata_device_t *slave = ata_get_device(channel * 2 + 1);
    if (slave && slave->present && !slave->is_atapi) return slave;
    return NULL;
}

int ide_init(void) {
    ata_init();
    for (int i = 0; i < 2; i++) {
        chans[i].base_io = 0x1F0 + i * 0x100;
        chans[i].channel = (uint8_t)i;
        chans[i].present = (ide_device(i) != NULL) ? 1 : 0;
    }
    kprintf("[IDE] Initialized 2 IDE channels (%s, %s)\n",
            chans[0].present ? "Primary active" : "Primary empty",
            chans[1].present ? "Secondary active" : "Secondary empty");
    return 0;
}

int ide_read_sectors(uint8_t channel, uint32_t lba, uint8_t *buf, uint32_t count) {
    if (channel > 1) return -1;
    ata_device_t *dev = ide_device(channel);
    if (!dev) return -1;
    return ata_read_sectors(dev, lba, count, buf);
}

int ide_write_sectors(uint8_t channel, uint32_t lba, const uint8_t *buf, uint32_t count) {
    if (channel > 1) return -1;
    ata_device_t *dev = ide_device(channel);
    if (!dev) return -1;
    return ata_write_sectors(dev, lba, count, buf);
}
