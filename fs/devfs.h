#ifndef DEVFS_H
#define DEVFS_H
#include "../include/system.h"

#include "vfs.h"

vfs_node_t *devfs_init(void);
/* Register /dev/sd* nodes for detected ATA disks; call after ide_init() too. */
void devfs_register_blocks(void);

#endif

