#include "optical.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#include "ata.h"
#endif

static optical_drive_t g_optical;

void optical_init(void) {
    memset(&g_optical, 0, sizeof(g_optical));
    g_optical.sector_size = OPTICAL_SECTOR_SIZE;
#ifndef MYOS_HOST_TEST
    for (int i = 0; i < 4; i++) {
        ata_device_t *dev = ata_get_device(i);
        if (dev && dev->present && dev->is_atapi) {
            g_optical.present = 1;
            if (dev->model[0]) {
                strncpy(g_optical.model, dev->model, sizeof(g_optical.model) - 1);
                g_optical.model[sizeof(g_optical.model) - 1] = '\0';
            } else {
                strcpy(g_optical.model, "ATAPI CD/DVD-ROM");
            }
            break;
        }
    }
    if (g_optical.present) {
        driver_register("optical", "storage", "ready", "ATAPI Optical Drive (CD/DVD/BD)");
    } else {
        driver_register("optical", "storage", "none", "ATAPI optical drive not attached");
    }
#else
    strcpy(g_optical.model, "ATAPI CD/DVD-ROM");
#endif
}

int optical_build_atapi_read10(uint8_t pkt[12], uint32_t lba, uint16_t sectors) {
    if (!pkt || sectors == 0) return -1;
    memset(pkt, 0, 12);
    pkt[0] = ATAPI_CMD_READ10;
    pkt[2] = (uint8_t)((lba >> 24) & 0xFFU);
    pkt[3] = (uint8_t)((lba >> 16) & 0xFFU);
    pkt[4] = (uint8_t)((lba >> 8) & 0xFFU);
    pkt[5] = (uint8_t)(lba & 0xFFU);
    pkt[7] = (uint8_t)((sectors >> 8) & 0xFFU);
    pkt[8] = (uint8_t)(sectors & 0xFFU);
    return 0;
}

int optical_build_eject_pkt(uint8_t pkt[12], int eject) {
    if (!pkt) return -1;
    memset(pkt, 0, 12);
    pkt[0] = ATAPI_CMD_START_STOP;
    pkt[4] = eject ? 0x02U : 0x03U; /* LoEj=1, Start=0(eject)/1(load) */
    return 0;
}

int optical_parse_capacity(const uint8_t resp[8], uint32_t *sectors_out, uint32_t *sec_size_out) {
    if (!resp || !sectors_out || !sec_size_out) return -1;
    uint32_t last_lba = ((uint32_t)resp[0] << 24) | ((uint32_t)resp[1] << 16) |
                        ((uint32_t)resp[2] << 8) | resp[3];
    uint32_t blk_sz = ((uint32_t)resp[4] << 24) | ((uint32_t)resp[5] << 16) |
                      ((uint32_t)resp[6] << 8) | resp[7];
    *sectors_out = last_lba + 1U;
    *sec_size_out = blk_sz;
    return 0;
}

const optical_drive_t *optical_get_info(void) {
    return &g_optical;
}
