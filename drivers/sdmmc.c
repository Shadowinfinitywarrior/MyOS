#include "sdmmc.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../include/blkdev.h"
#include "../lib/printf.h"
#endif

static sdmmc_t g_sdmmc;

uint16_t sdmmc_encode_cmd(uint8_t cmd_idx, uint8_t resp_type, int has_data) {
    uint16_t val = ((uint16_t)(cmd_idx & 0x3FU) << 8);
    val |= (uint16_t)(resp_type & 0x03U);
    if (has_data) val |= (1U << 5);
    return val;
}

#ifndef MYOS_HOST_TEST
static inline uint32_t sdhci_r32(uint32_t off) {
    return *(volatile uint32_t *)((uintptr_t)g_sdmmc.mmio_base + off);
}
static inline void sdhci_w32(uint32_t off, uint32_t v) {
    *(volatile uint32_t *)((uintptr_t)g_sdmmc.mmio_base + off) = v;
}
static inline void sdhci_w16(uint32_t off, uint16_t v) {
    *(volatile uint16_t *)((uintptr_t)g_sdmmc.mmio_base + off) = v;
}
static inline uint8_t sdhci_r8(uint32_t off) {
    return *(volatile uint8_t *)((uintptr_t)g_sdmmc.mmio_base + off);
}
static inline void sdhci_w8(uint32_t off, uint8_t v) {
    *(volatile uint8_t *)((uintptr_t)g_sdmmc.mmio_base + off) = v;
}

static int sdhci_send_cmd(uint8_t cmd, uint32_t arg, uint8_t resp_type, int has_data) {
    if (!g_sdmmc.mmio_base) return -1;
    for (volatile int s = 0; s < 100000; s++) {
        if (!(sdhci_r32(SDHCI_REG_PRESENT_STAT) & 0x03U)) break;
    }
    sdhci_w32(SDHCI_REG_INT_STATUS, 0xFFFFFFFFU);
    sdhci_w32(SDHCI_REG_ARGUMENT, arg);
    sdhci_w16(SDHCI_REG_COMMAND, sdmmc_encode_cmd(cmd, resp_type, has_data));
    for (volatile int s = 0; s < 200000; s++) {
        uint32_t st = sdhci_r32(SDHCI_REG_INT_STATUS);
        if (st & 0x8000U) return -1; /* Error interrupt */
        if (st & 0x0001U) {          /* Command complete */
            sdhci_w32(SDHCI_REG_INT_STATUS, 0x0001U);
            return 0;
        }
    }
    return -1;
}

static int sdmmc_blk_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    (void)dev;
    return sdmmc_read_blocks((uint32_t)lba, buf, count);
}

static int sdmmc_blk_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    (void)dev;
    return sdmmc_write_blocks((uint32_t)lba, buf, count);
}

int sdmmc_init(void) {
    memset(&g_sdmmc, 0, sizeof(g_sdmmc));
    pci_device_t dev;
    if (pci_find_by_class(0x08, 0x05, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        uint64_t bar0 = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 0);
        void *mapped = bar0 ? paging_map_mmio(bar0, 4096) : NULL;
        if (mapped) {
            g_sdmmc.mmio_base = (uint64_t)(uintptr_t)mapped;
            g_sdmmc.base_io = (uint32_t)bar0;
            /* Software reset all */
            sdhci_w8(SDHCI_REG_SW_RESET, 0x01U);
            for (volatile int i = 0; i < 10000 && (sdhci_r8(SDHCI_REG_SW_RESET) & 0x01U); i++) {}
            /* Power 3.3V + internal clock */
            sdhci_w8(SDHCI_REG_POWER_CTL, 0x0FU);
            sdhci_w16(SDHCI_REG_CLOCK_CTL, 0x0001U);
            uint32_t pstat = sdhci_r32(SDHCI_REG_PRESENT_STAT);
            g_sdmmc.card_present = (pstat & (1U << 16)) ? 1 : 0;
            if (g_sdmmc.card_present) {
                sdhci_send_cmd(SD_CMD_GO_IDLE, 0, 0, 0);
                if (sdhci_send_cmd(SD_CMD_SEND_IF_COND, 0x1AAU, 2, 0) == 0) {
                    g_sdmmc.is_sdhc = 1;
                }
                sdhci_send_cmd(SD_CMD_APP_CMD, 0, 2, 0);
                sdhci_send_cmd(SD_ACMD_OP_COND, 0x40300000U, 2, 0);
                sdhci_send_cmd(SD_CMD_ALL_SEND_CID, 0, 1, 0);
                if (sdhci_send_cmd(SD_CMD_SEND_REL_ADDR, 0, 2, 0) == 0) {
                    g_sdmmc.rca = (uint16_t)(sdhci_r32(SDHCI_REG_RESPONSE0) >> 16);
                }
                sdhci_send_cmd(SD_CMD_SELECT_CARD, (uint32_t)g_sdmmc.rca << 16, 3, 0);
                g_sdmmc.capacity_blocks = 32768; /* Default until CSD read */
                blkdev_register("mmcblk0", g_sdmmc.capacity_blocks, NULL,
                                sdmmc_blk_read, sdmmc_blk_write, NULL);
            }
            kprintf("[SDMMC] SDHCI controller at 0x%llx (card=%d)\n",
                    (unsigned long long)bar0, g_sdmmc.card_present);
            driver_register("sdmmc", "storage",
                            g_sdmmc.card_present ? "ready" : "standby",
                            "SD/MMC Host Controller (SDHCI)");
            return 0;
        }
    }
    driver_register("sdmmc", "storage", "none", "SD/MMC Host Controller not attached");
    return 0;
}

int sdmmc_read_blocks(uint32_t lba, void *buf, uint32_t count) {
    if (!g_sdmmc.mmio_base || !g_sdmmc.card_present || !buf || count == 0) return -1;
    uint32_t *dst = (uint32_t *)buf;
    for (uint32_t b = 0; b < count; b++) {
        uint32_t addr = g_sdmmc.is_sdhc ? (lba + b) : ((lba + b) * 512U);
        sdhci_w16(SDHCI_REG_BLOCK_SIZE, 512);
        sdhci_w16(SDHCI_REG_BLOCK_COUNT, 1);
        sdhci_w16(SDHCI_REG_TRANSFER_MOD, 0x0010U); /* Read */
        if (sdhci_send_cmd(SD_CMD_READ_SINGLE, addr, 2, 1) != 0) return -1;
        for (int w = 0; w < 128; w++) {
            dst[b * 128U + (uint32_t)w] = sdhci_r32(SDHCI_REG_BUFFER_DATA);
        }
    }
    return 0;
}

int sdmmc_write_blocks(uint32_t lba, const void *buf, uint32_t count) {
    if (!g_sdmmc.mmio_base || !g_sdmmc.card_present || !buf || count == 0) return -1;
    const uint32_t *src = (const uint32_t *)buf;
    for (uint32_t b = 0; b < count; b++) {
        uint32_t addr = g_sdmmc.is_sdhc ? (lba + b) : ((lba + b) * 512U);
        sdhci_w16(SDHCI_REG_BLOCK_SIZE, 512);
        sdhci_w16(SDHCI_REG_BLOCK_COUNT, 1);
        sdhci_w16(SDHCI_REG_TRANSFER_MOD, 0x0000U); /* Write */
        if (sdhci_send_cmd(SD_CMD_WRITE_SINGLE, addr, 2, 1) != 0) return -1;
        for (int w = 0; w < 128; w++) {
            sdhci_w32(SDHCI_REG_BUFFER_DATA, src[b * 128U + (uint32_t)w]);
        }
    }
    return 0;
}
#else
int sdmmc_init(void) { memset(&g_sdmmc, 0, sizeof(g_sdmmc)); return 0; }
int sdmmc_read_blocks(uint32_t lba, void *buf, uint32_t count) { (void)lba; (void)buf; (void)count; return -1; }
int sdmmc_write_blocks(uint32_t lba, const void *buf, uint32_t count) { (void)lba; (void)buf; (void)count; return -1; }
#endif
