#ifndef SDMMC_H
#define SDMMC_H

#include "../include/types.h"

#define SDHCI_REG_SDMA_ADDR    0x00
#define SDHCI_REG_BLOCK_SIZE   0x04
#define SDHCI_REG_BLOCK_COUNT  0x06
#define SDHCI_REG_ARGUMENT     0x08
#define SDHCI_REG_TRANSFER_MOD 0x0C
#define SDHCI_REG_COMMAND      0x0E
#define SDHCI_REG_RESPONSE0    0x10
#define SDHCI_REG_BUFFER_DATA  0x20
#define SDHCI_REG_PRESENT_STAT 0x24
#define SDHCI_REG_POWER_CTL    0x29
#define SDHCI_REG_CLOCK_CTL    0x2C
#define SDHCI_REG_SW_RESET     0x2F
#define SDHCI_REG_INT_STATUS   0x30
#define SDHCI_REG_INT_ENABLE   0x34

#define SD_CMD_GO_IDLE         0
#define SD_CMD_ALL_SEND_CID    2
#define SD_CMD_SEND_REL_ADDR   3
#define SD_CMD_SELECT_CARD     7
#define SD_CMD_SEND_IF_COND    8
#define SD_CMD_SET_BLOCKLEN    16
#define SD_CMD_READ_SINGLE     17
#define SD_CMD_READ_MULTIPLE   18
#define SD_CMD_WRITE_SINGLE    24
#define SD_CMD_WRITE_MULTIPLE  25
#define SD_CMD_APP_CMD         55
#define SD_ACMD_OP_COND        41

typedef struct {
    uint64_t mmio_base;
    uint32_t base_io;
    int      card_present;
    int      is_sdhc;
    uint16_t rca;
    uint64_t capacity_blocks;
} sdmmc_t;

int  sdmmc_init(void);
int  sdmmc_read_blocks(uint32_t lba, void *buf, uint32_t count);
int  sdmmc_write_blocks(uint32_t lba, const void *buf, uint32_t count);
uint16_t sdmmc_encode_cmd(uint8_t cmd_idx, uint8_t resp_type, int has_data);

#endif
