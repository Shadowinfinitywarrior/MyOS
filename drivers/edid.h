#ifndef EDID_H
#define EDID_H

#include "../include/types.h"

#define EDID_MAX_MODES 8

typedef struct edid_mode {
    uint16_t width;
    uint16_t height;
    uint16_t refresh_hz;
    uint32_t pixel_clock_khz;
    uint16_t h_blank;
    uint16_t v_blank;
} edid_mode_t;

typedef struct edid_info {
    uint8_t     valid;
    char        manufacturer[4];
    uint16_t    product_code;
    uint32_t    serial_number;
    uint8_t     version;
    uint8_t     revision;
    uint8_t     width_cm;
    uint8_t     height_cm;
    int         mode_count;
    edid_mode_t modes[EDID_MAX_MODES];
    edid_mode_t active_mode;
} edid_info_t;

int  edid_parse(const uint8_t raw[128], edid_info_t *out);
int  edid_set_mode(edid_info_t *info, uint16_t width, uint16_t height, uint16_t refresh_hz);
void edid_init(void);

#endif
