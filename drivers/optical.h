#ifndef OPTICAL_H
#define OPTICAL_H

#include "../include/types.h"

#define OPTICAL_SECTOR_SIZE 2048U

#define ATAPI_CMD_TEST_UNIT_READY 0x00U
#define ATAPI_CMD_INQUIRY         0x12U
#define ATAPI_CMD_START_STOP      0x1BU
#define ATAPI_CMD_READ_CAPACITY   0x25U
#define ATAPI_CMD_READ10          0x28U
#define ATAPI_CMD_READ_TOC        0x43U

typedef struct optical_drive {
    uint8_t  present;
    uint8_t  media_loaded;
    uint8_t  tray_open;
    uint32_t total_sectors;
    uint32_t sector_size;
    char     model[32];
} optical_drive_t;

void optical_init(void);
int  optical_build_atapi_read10(uint8_t pkt[12], uint32_t lba, uint16_t sectors);
int  optical_build_eject_pkt(uint8_t pkt[12], int eject);
int  optical_parse_capacity(const uint8_t resp[8], uint32_t *sectors_out, uint32_t *sec_size_out);
const optical_drive_t *optical_get_info(void);

#endif
