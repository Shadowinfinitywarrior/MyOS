#include "hda.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../lib/printf.h"
#endif

static hda_t g_hda;

uint32_t hda_make_verb(uint8_t cad, uint8_t nid, uint32_t verb_payload) {
    return ((uint32_t)(cad & 0x0FU) << 28) |
           ((uint32_t)(nid & 0xFFU) << 20) |
           (verb_payload & 0xFFFFFU);
}

uint16_t hda_encode_format(uint32_t sample_rate, uint8_t channels, uint8_t bits) {
    uint16_t fmt = 0;
    if (sample_rate == 44100U) fmt |= (1U << 14); /* 44.1 kHz base */
    if (sample_rate == 96000U) fmt |= (1U << 11); /* x2 */
    if (bits == 24) fmt |= (3U << 4);
    else if (bits == 16) fmt |= (1U << 4);
    if (channels > 0 && channels <= 16) fmt |= (uint16_t)(channels - 1U);
    return fmt;
}

#ifndef MYOS_HOST_TEST
static inline void hda_w32(uint32_t off, uint32_t v) {
    *(volatile uint32_t *)((uintptr_t)g_hda.mmio_base + off) = v;
}
static inline uint32_t hda_r32(uint32_t off) {
    return *(volatile uint32_t *)((uintptr_t)g_hda.mmio_base + off);
}
static inline void hda_w16(uint32_t off, uint16_t v) {
    *(volatile uint16_t *)((uintptr_t)g_hda.mmio_base + off) = v;
}
static inline void hda_w8(uint32_t off, uint8_t v) {
    *(volatile uint8_t *)((uintptr_t)g_hda.mmio_base + off) = v;
}

int hda_init(void) {
    memset(&g_hda, 0, sizeof(g_hda));
    pci_device_t dev;
    if (pci_find_by_class(0x04, 0x03, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        uint64_t bar0_phys = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 0);
        if (dev.bar_is_io[0] || !bar0_phys) {
            driver_register("hda", "audio", "error", "Intel HDA BAR0 unassigned or invalid");
            return -1;
        }
        void *mapped = paging_map_mmio(bar0_phys, 16384);
        if (!mapped) {
            driver_register("hda", "audio", "error", "Intel HDA MMIO mapping failed");
            return -1;
        }
        g_hda.mmio_base = (uint64_t)(uintptr_t)mapped;
        uint32_t gctl = hda_r32(HDA_REG_GCTL);
        if (gctl == 0xFFFFFFFFU) {
            g_hda.mmio_base = 0;
            driver_register("hda", "audio", "error", "Intel HDA controller unresponsive");
            return -1;
        }
        hda_w32(HDA_REG_GCTL, gctl | 1U);
        barrier();
        for (volatile int i = 0; i < 10000 && !(hda_r32(HDA_REG_GCTL) & 1U); i++) {}
        barrier();

        uint16_t statests = *(volatile uint16_t *)((uintptr_t)mapped + HDA_REG_STATESTS);
        if (statests == 0xFFFFU) statests = 0;
        int codecs = 0;
        for (int c = 0; c < 15; c++) {
            if (statests & (1U << c)) codecs++;
        }
        g_hda.codec_count = codecs > 0 ? (uint32_t)codecs : 1U;

        /* Setup CORB/RIRB rings & BDL page */
        g_hda.corb_phys = pmm_alloc_page();
        g_hda.rirb_phys = pmm_alloc_page();
        g_hda.bdl_phys  = pmm_alloc_page();
        g_hda.dma_phys  = pmm_alloc_page();
        if (g_hda.corb_phys && g_hda.rirb_phys) {
            memset((void *)(uintptr_t)g_hda.corb_phys, 0, 4096);
            memset((void *)(uintptr_t)g_hda.rirb_phys, 0, 4096);
            barrier();
            hda_w32(HDA_REG_CORBLBASE, (uint32_t)(g_hda.corb_phys & 0xFFFFFFFFULL));
            hda_w32(HDA_REG_CORBUBASE, (uint32_t)(g_hda.corb_phys >> 32));
            hda_w32(HDA_REG_RIRBLBASE, (uint32_t)(g_hda.rirb_phys & 0xFFFFFFFFULL));
            hda_w32(HDA_REG_RIRBUBASE, (uint32_t)(g_hda.rirb_phys >> 32));
            barrier();
            hda_w8(HDA_REG_CORBCTL, 0x02U); /* Run CORB */
            hda_w8(HDA_REG_RIRBCTL, 0x02U); /* Run RIRB */
        } else {
            if (g_hda.corb_phys) { pmm_free_page(g_hda.corb_phys); g_hda.corb_phys = 0; }
            if (g_hda.rirb_phys) { pmm_free_page(g_hda.rirb_phys); g_hda.rirb_phys = 0; }
        }

        kprintf("[HDA] Intel High Definition Audio at %02x:%02x.%x (codecs=%u)\n",
                dev.loc.bus, dev.loc.slot, dev.loc.func, g_hda.codec_count);
        driver_register("hda", "audio", "ready", "Intel High Definition Audio Controller");
        return 0;
    }

    driver_register("hda", "audio", "none", "Intel HD Audio not present (AC'97/Speaker active)");
    return 0;
}

int hda_play_stream(int stream_id, const void *buf, size_t len) {
    (void)stream_id;
    if (!g_hda.mmio_base || !g_hda.bdl_phys || !g_hda.dma_phys || !buf || len == 0) return -1;
    size_t copy_len = len > 4096 ? 4096 : len;
    memcpy((void *)(uintptr_t)g_hda.dma_phys, buf, copy_len);

    hda_bdl_entry_t *bdl = (hda_bdl_entry_t *)(uintptr_t)g_hda.bdl_phys;
    bdl[0].addr = g_hda.dma_phys;
    bdl[0].length = (uint32_t)copy_len;
    bdl[0].ioc = 1;
    bdl[1].addr = g_hda.dma_phys;
    bdl[1].length = (uint32_t)copy_len;
    bdl[1].ioc = 1;
    barrier();

    uint32_t sd = HDA_SD0_BASE;
    hda_w32(sd + HDA_SD_CBL, (uint32_t)(copy_len * 2U));
    hda_w16(sd + HDA_SD_LVI, 1);
    hda_w16(sd + HDA_SD_FMT, hda_encode_format(48000, 2, 16));
    hda_w32(sd + HDA_SD_BDPL, (uint32_t)(g_hda.bdl_phys & 0xFFFFFFFFULL));
    hda_w32(sd + HDA_SD_BDPU, (uint32_t)(g_hda.bdl_phys >> 32));
    barrier();
    hda_w32(sd + HDA_SD_CTL, (1U << 20) | (1U << 1)); /* Stream=1 | RUN */
    return 0;
}
#else
int hda_init(void) { memset(&g_hda, 0, sizeof(g_hda)); return 0; }
int hda_play_stream(int stream_id, const void *buf, size_t len) {
    (void)stream_id; (void)buf; (void)len; return -1;
}
#endif
