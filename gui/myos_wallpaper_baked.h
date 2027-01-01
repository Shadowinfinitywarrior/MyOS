#ifndef GUI_MYOS_WALLPAPER_BAKED_H
#define GUI_MYOS_WALLPAPER_BAKED_H

#include "../include/types.h"

#define MYOS_WP_W 640
#define MYOS_WP_H 360

extern const uint16_t myos_wp_rgb565[230400];

static inline void myos_wp_render(uint32_t *dst, int stride_px,
                                  int dst_w, int dst_h, int dim_pct) {
    if (!dst || stride_px <= 0 || dst_w <= 0 || dst_h <= 0) return;
    if (dim_pct < 0) dim_pct = 0;
    if (dim_pct > 90) dim_pct = 90;
    int keep = 256 - (dim_pct * 256) / 100;
    for (int y = 0; y < dst_h; y++) {
        int fy = (y * (MYOS_WP_H - 1) * 256) / (dst_h > 1 ? dst_h - 1 : 1);
        int y0 = fy >> 8;
        int y1 = (y0 + 1 < MYOS_WP_H) ? (y0 + 1) : y0;
        int wy = fy & 255;
        int iwy = 256 - wy;
        const uint16_t *r0 = myos_wp_rgb565 + (size_t)y0 * MYOS_WP_W;
        const uint16_t *r1 = myos_wp_rgb565 + (size_t)y1 * MYOS_WP_W;
        uint32_t *out = dst + (size_t)y * (size_t)stride_px;
        for (int x = 0; x < dst_w; x++) {
            int fx = (x * (MYOS_WP_W - 1) * 256) / (dst_w > 1 ? dst_w - 1 : 1);
            int x0 = fx >> 8;
            int x1 = (x0 + 1 < MYOS_WP_W) ? (x0 + 1) : x0;
            int wx = fx & 255;
            int iwx = 256 - wx;
            uint16_t p00 = r0[x0], p10 = r0[x1];
            uint16_t p01 = r1[x0], p11 = r1[x1];
            int r00 = (p00 >> 11) & 31, r10 = (p10 >> 11) & 31;
            int r01 = (p01 >> 11) & 31, r11 = (p11 >> 11) & 31;
            int g00 = (p00 >> 5)  & 63, g10 = (p10 >> 5)  & 63;
            int g01 = (p01 >> 5)  & 63, g11 = (p11 >> 5)  & 63;
            int b00 = p00 & 31,         b10 = p10 & 31;
            int b01 = p01 & 31,         b11 = p11 & 31;
            int rt = (r00 * iwx + r10 * wx) >> 8;
            int rb = (r01 * iwx + r11 * wx) >> 8;
            int gt = (g00 * iwx + g10 * wx) >> 8;
            int gb = (g01 * iwx + g11 * wx) >> 8;
            int bt = (b00 * iwx + b10 * wx) >> 8;
            int bb = (b01 * iwx + b11 * wx) >> 8;
            int rr = (rt * iwy + rb * wy) >> 8;
            int gg = (gt * iwy + gb * wy) >> 8;
            int bl = (bt * iwy + bb * wy) >> 8;
            rr = (rr * 255) / 31;
            gg = (gg * 255) / 63;
            bl = (bl * 255) / 31;
            if (dim_pct > 0) {
                rr = (rr * keep) >> 8;
                gg = (gg * keep) >> 8;
                bl = (bl * keep) >> 8;
            }
            out[x] = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bl;
        }
    }
}

#endif /* GUI_MYOS_WALLPAPER_BAKED_H */
