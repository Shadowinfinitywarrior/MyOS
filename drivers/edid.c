#include "edid.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static const uint8_t edid_hdr_magic[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

void edid_init(void) {
#ifndef MYOS_HOST_TEST
    driver_register("edid", "display", "ready", "EDID & Display Mode Setting Driver");
#endif
}

int edid_parse(const uint8_t raw[128], edid_info_t *out) {
    if (!raw || !out) return -1;
    if (memcmp(raw, edid_hdr_magic, 8) != 0) return -1;

    uint8_t sum = 0;
    for (int i = 0; i < 128; i++) sum = (uint8_t)(sum + raw[i]);
    if (sum != 0) return -1;

    memset(out, 0, sizeof(*out));
    out->valid = 1;

    uint16_t mfg = ((uint16_t)raw[8] << 8) | raw[9];
    out->manufacturer[0] = (char)(((mfg >> 10) & 0x1FU) + 'A' - 1);
    out->manufacturer[1] = (char)(((mfg >> 5) & 0x1FU) + 'A' - 1);
    out->manufacturer[2] = (char)((mfg & 0x1FU) + 'A' - 1);
    out->manufacturer[3] = '\0';

    out->product_code = (uint16_t)raw[10] | ((uint16_t)raw[11] << 8);
    out->serial_number = (uint32_t)raw[12] | ((uint32_t)raw[13] << 8) |
                         ((uint32_t)raw[14] << 16) | ((uint32_t)raw[15] << 24);
    out->version = raw[18];
    out->revision = raw[19];
    out->width_cm = raw[21];
    out->height_cm = raw[22];

    /* Parse up to 4 18-byte Detailed Timing Descriptors at offset 54 */
    for (int d = 0; d < 4 && out->mode_count < EDID_MAX_MODES; d++) {
        const uint8_t *dtd = raw + 54 + d * 18;
        uint16_t pclk_10khz = (uint16_t)dtd[0] | ((uint16_t)dtd[1] << 8);
        if (pclk_10khz == 0) continue;

        uint16_t h_active = (uint16_t)dtd[2] | (((uint16_t)(dtd[4] >> 4) & 0x0FU) << 8);
        uint16_t h_blank  = (uint16_t)dtd[3] | (((uint16_t)(dtd[4] & 0x0FU)) << 8);
        uint16_t v_active = (uint16_t)dtd[5] | (((uint16_t)(dtd[7] >> 4) & 0x0FU) << 8);
        uint16_t v_blank  = (uint16_t)dtd[6] | (((uint16_t)(dtd[7] & 0x0FU)) << 8);
        if (h_active == 0 || v_active == 0) continue;

        uint32_t h_total = (uint32_t)h_active + h_blank;
        uint32_t v_total = (uint32_t)v_active + v_blank;
        uint32_t pclk_hz = (uint32_t)pclk_10khz * 10000U;
        uint16_t hz = (h_total && v_total) ? (uint16_t)(pclk_hz / (h_total * v_total)) : 60U;

        edid_mode_t *m = &out->modes[out->mode_count++];
        m->width = h_active;
        m->height = v_active;
        m->refresh_hz = hz ? hz : 60U;
        m->pixel_clock_khz = (uint32_t)pclk_10khz * 10U;
        m->h_blank = h_blank;
        m->v_blank = v_blank;
    }

    if (out->mode_count > 0) {
        out->active_mode = out->modes[0];
    }
    return 0;
}

int edid_set_mode(edid_info_t *info, uint16_t width, uint16_t height, uint16_t refresh_hz) {
    if (!info || !info->valid) return -1;
    for (int i = 0; i < info->mode_count; i++) {
        if (info->modes[i].width == width && info->modes[i].height == height &&
            (refresh_hz == 0 || info->modes[i].refresh_hz == refresh_hz)) {
            info->active_mode = info->modes[i];
            return 0;
        }
    }
    return -1;
}
