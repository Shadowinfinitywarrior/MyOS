#ifndef BLKDEV_H
#define BLKDEV_H

#include "types.h"

/*
 * Block device abstraction (Checklist E1).
 *
 * Every filesystem and every storage driver talks to disks through this
 * layer: drivers register a block_device_t with 512-byte logical sectors,
 * and FS code calls blkdev_read/blkdev_write on a device handle instead of
 * poking ata_read_sectors()/virtio_blk_write() directly. Partition devices
 * (sda1, nvme0n1p2, ...) are block devices whose I/O is shifted by a fixed
 * sector offset, so a filesystem never needs to know it lives on a partition.
 */

#define BLKDEV_NAME_MAX     32
#define BLKDEV_MAX_DEVICES  32
#define BLKDEV_SECTOR_SIZE  512

/* Partition type GUIDs (mixed-endian, as stored on disk) */
extern const uint8_t BLKDEV_GUID_EFI_SYSTEM[16];
extern const uint8_t BLKDEV_GUID_LINUX_DATA[16];
extern const uint8_t BLKDEV_GUID_LINUX_SWAP[16];
extern const uint8_t BLKDEV_GUID_MS_BASIC_DATA[16];

typedef struct block_device {
    char name[BLKDEV_NAME_MAX];
    uint64_t total_sectors;
    uint32_t sector_size;
    uint32_t max_sectors_per_io;
    bool removable;
    bool read_only;
    bool installer_unlocked;
    bool present;
    int index;
    void *priv;                          /* backend private data */
    int (*read)(struct block_device *dev, uint64_t lba, uint32_t count, void *buf);
    int (*write)(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf);
    int (*flush)(struct block_device *dev);
    struct block_device *whole;          /* disk for partitions, NULL for whole disks */
    uint64_t part_offset;                /* partition start sector on the whole disk */
} block_device_t;

/* Registry */
void blkdev_init(void);
block_device_t *blkdev_register(const char *name, uint64_t total_sectors,
                                void *priv,
                                int (*read)(block_device_t *, uint64_t, uint32_t, void *),
                                int (*write)(block_device_t *, uint64_t, uint32_t, const void *),
                                int (*flush)(block_device_t *));
block_device_t *blkdev_register_partition(block_device_t *whole, const char *name,
                                          uint64_t offset_sectors, uint64_t total_sectors,
                                          bool removable);
int blkdev_unregister(block_device_t *dev);
block_device_t *blkdev_get(const char *name);
int blkdev_count(void);
block_device_t *blkdev_at(int index);
block_device_t *blkdev_first_disk(void);   /* first whole (non-partition) disk */

/* I/O - lba is relative to the device (partition-aware). Chunks large
 * requests to the backend's max_sectors_per_io. Returns 0 on success. */
int blkdev_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf);
int blkdev_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf);
int blkdev_flush(block_device_t *dev);

/* Central write policy: all whole disks remain permanently read-only.
 * Only an explicitly verified MyOS partition device may be unlocked. */
void blkdev_set_verified_boot_disk(block_device_t *dev);
void blkdev_set_partition_writable(block_device_t *part, bool allow);
bool blkdev_is_writable(const block_device_t *dev);
int  blkdev_test_ro_protection(void);

typedef struct {
    block_device_t *dev;
    uint64_t lba;
    uint32_t count;
    uint8_t  is_write;
    void    *buf;
} blk_io_req_t;

int blkdev_sched_submit(const blk_io_req_t *req);
int blkdev_sched_dispatch_all(void);

/* Partition scanning: MBR (incl. one level of extended partitions) then GPT.
 * Registers sdaN/pN devices for every partition found on `disk`. */
int blkdev_scan_partitions(block_device_t *disk);
const char *blkdev_partition_type_name(const uint8_t type_guid[16]);

/* Backend registration helpers (one call per discovered controller/disk) */
void blkdev_register_virtio_blk(void);
void blkdev_register_ata_disks(void);

#endif