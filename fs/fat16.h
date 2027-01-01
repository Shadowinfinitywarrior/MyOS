#ifndef FAT16_H
#define FAT16_H

#include "vfs.h"
#include "../include/blkdev.h"

/* FAT12/16/32 driver (Checklist E9: FAT32 + long file names on top of the
 * block-device layer). All I/O goes through bcache -> blkdev. */
vfs_node_t *fat_mount(block_device_t *dev);
const char *fat_probe(block_device_t *dev);

#endif