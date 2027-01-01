#include "gpt.h"
#include "../drivers/ata.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static int ata_read_callback(uint64_t lba, uint32_t count, void* buf){
    /* Use first ATA device for now. The old code truncated lba to 32 bits
     * (wrong sectors past 2 TiB) and count to 8 bits (max 255 sectors per
     * request). Chunk large reads instead of truncating. */
    extern ata_device_t* ata_devices[];
    if(!ata_devices[0]) return -1;
    uint32_t done = 0;
    while (done < count) {
        uint32_t chunk = count - done;
        if (chunk > 255) chunk = 255;          /* ATA PIO limit per command */
        if (lba + done > 0xFFFFFFFFULL) {
            /* Beyond 32-bit LBA needs 48-bit addressing; fail loudly rather
             * than silently reading the wrong sector. */
            return -1;
        }
        int r = ata_read_sectors(ata_devices[0], (uint32_t)(lba + done),
                                 (uint8_t)chunk, (uint8_t*)buf + done * 512);
        if (r < 0) return r;
        done += chunk;
    }
    return 0;
}

void gpt_init_storage(void){
    int n = gpt_detect(ata_read_callback);
    if(n>0){
        kprintf("[GPT] Detected %d partitions\n", n);
        gpt_list_partitions();
    } else {
        kprintf("[GPT] No GPT found, fallback to MBR\n");
    }
}
