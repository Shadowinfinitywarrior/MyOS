#ifndef HDA_H
#define HDA_H

#include "../include/types.h"

#define HDA_REG_GCTL      0x08
#define HDA_REG_STATESTS  0x0E
#define HDA_REG_CORBLBASE 0x40
#define HDA_REG_CORBUBASE 0x44
#define HDA_REG_CORBWP    0x48
#define HDA_REG_CORBRP    0x4A
#define HDA_REG_CORBCTL   0x4C
#define HDA_REG_RIRBLBASE 0x50
#define HDA_REG_RIRBUBASE 0x54
#define HDA_REG_RIRBWP    0x58
#define HDA_REG_RIRBCTL   0x5C

#define HDA_SD0_BASE      0x100
#define HDA_SD_CTL        0x00
#define HDA_SD_CBL        0x08
#define HDA_SD_LVI        0x0C
#define HDA_SD_FMT        0x12
#define HDA_SD_BDPL       0x18
#define HDA_SD_BDPU       0x1C

typedef struct hda_bdl_entry {
    uint64_t addr;
    uint32_t length;
    uint32_t ioc;
} PACKED hda_bdl_entry_t;

typedef struct {
    uint64_t mmio_base;
    uint32_t codec_count;
    uint64_t corb_phys;
    uint64_t rirb_phys;
    uint64_t bdl_phys;
    uint64_t dma_phys;
    uint16_t corb_wp;
} hda_t;

int      hda_init(void);
int      hda_play_stream(int stream_id, const void *buf, size_t len);
uint32_t hda_make_verb(uint8_t cad, uint8_t nid, uint32_t verb_payload);
uint16_t hda_encode_format(uint32_t sample_rate, uint8_t channels, uint8_t bits);

#endif
