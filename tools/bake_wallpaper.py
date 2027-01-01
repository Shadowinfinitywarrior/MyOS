#!/usr/bin/env python3
"""Bake wallpaper.png into a single .c file (gui/myos_wallpaper_baked.c) and header
(gui/myos_wallpaper_baked.h) so myos_wp_rgb565[] is stored only ONCE in .rodata."""
import os
from PIL import Image

SRC = "wallpaper.png"
DST_H = "gui/myos_wallpaper_baked.h"
DST_C = "gui/myos_wallpaper_baked.c"
OUT_W = 640
OUT_H = 360

def to_rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)

def main():
    img = Image.open(SRC).convert("RGB")
    resized = img.resize((OUT_W, OUT_H), Image.LANCZOS)
    pixels = list(resized.getdata())
    os.makedirs(os.path.dirname(DST_H), exist_ok=True)

    with open(DST_C, "w") as fc:
        fc.write('#include "myos_wallpaper_baked.h"\n\n')
        fc.write(f"/* Auto-generated from {SRC} ({img.size[0]}x{img.size[1]}) -> {OUT_W}x{OUT_H} RGB565 */\n")
        fc.write(f"const uint16_t myos_wp_rgb565[{OUT_W * OUT_H}] = {{\n")
        for i in range(0, len(pixels), 12):
            chunk = pixels[i:i+12]
            vals = [f"0x{to_rgb565(r, g, b):04X}u" for (r, g, b) in chunk]
            fc.write("    " + ", ".join(vals) + ",\n")
        fc.write("};\n")

    with open(DST_H, "w") as fh:
        fh.write("#ifndef GUI_MYOS_WALLPAPER_BAKED_H\n")
        fh.write("#define GUI_MYOS_WALLPAPER_BAKED_H\n\n")
        fh.write('#include "../include/types.h"\n\n')
        fh.write(f"#define MYOS_WP_W {OUT_W}\n")
        fh.write(f"#define MYOS_WP_H {OUT_H}\n\n")
        fh.write(f"extern const uint16_t myos_wp_rgb565[{OUT_W * OUT_H}];\n\n")
        fh.write("static inline void myos_wp_render(uint32_t *dst, int stride_px,\n")
        fh.write("                                  int dst_w, int dst_h, int dim_pct) {\n")
        fh.write("    if (!dst || stride_px <= 0 || dst_w <= 0 || dst_h <= 0) return;\n")
        fh.write("    if (dim_pct < 0) dim_pct = 0;\n")
        fh.write("    if (dim_pct > 90) dim_pct = 90;\n")
        fh.write("    int keep = 256 - (dim_pct * 256) / 100;\n")
        fh.write("    for (int y = 0; y < dst_h; y++) {\n")
        fh.write("        int fy = (y * (MYOS_WP_H - 1) * 256) / (dst_h > 1 ? dst_h - 1 : 1);\n")
        fh.write("        int y0 = fy >> 8;\n")
        fh.write("        int y1 = (y0 + 1 < MYOS_WP_H) ? (y0 + 1) : y0;\n")
        fh.write("        int wy = fy & 255;\n")
        fh.write("        int iwy = 256 - wy;\n")
        fh.write("        const uint16_t *r0 = myos_wp_rgb565 + (size_t)y0 * MYOS_WP_W;\n")
        fh.write("        const uint16_t *r1 = myos_wp_rgb565 + (size_t)y1 * MYOS_WP_W;\n")
        fh.write("        uint32_t *out = dst + (size_t)y * (size_t)stride_px;\n")
        fh.write("        for (int x = 0; x < dst_w; x++) {\n")
        fh.write("            int fx = (x * (MYOS_WP_W - 1) * 256) / (dst_w > 1 ? dst_w - 1 : 1);\n")
        fh.write("            int x0 = fx >> 8;\n")
        fh.write("            int x1 = (x0 + 1 < MYOS_WP_W) ? (x0 + 1) : x0;\n")
        fh.write("            int wx = fx & 255;\n")
        fh.write("            int iwx = 256 - wx;\n")
        fh.write("            uint16_t p00 = r0[x0], p10 = r0[x1];\n")
        fh.write("            uint16_t p01 = r1[x0], p11 = r1[x1];\n")
        fh.write("            int r00 = (p00 >> 11) & 31, r10 = (p10 >> 11) & 31;\n")
        fh.write("            int r01 = (p01 >> 11) & 31, r11 = (p11 >> 11) & 31;\n")
        fh.write("            int g00 = (p00 >> 5)  & 63, g10 = (p10 >> 5)  & 63;\n")
        fh.write("            int g01 = (p01 >> 5)  & 63, g11 = (p11 >> 5)  & 63;\n")
        fh.write("            int b00 = p00 & 31,         b10 = p10 & 31;\n")
        fh.write("            int b01 = p01 & 31,         b11 = p11 & 31;\n")
        fh.write("            int rt = (r00 * iwx + r10 * wx) >> 8;\n")
        fh.write("            int rb = (r01 * iwx + r11 * wx) >> 8;\n")
        fh.write("            int gt = (g00 * iwx + g10 * wx) >> 8;\n")
        fh.write("            int gb = (g01 * iwx + g11 * wx) >> 8;\n")
        fh.write("            int bt = (b00 * iwx + b10 * wx) >> 8;\n")
        fh.write("            int bb = (b01 * iwx + b11 * wx) >> 8;\n")
        fh.write("            int rr = (rt * iwy + rb * wy) >> 8;\n")
        fh.write("            int gg = (gt * iwy + gb * wy) >> 8;\n")
        fh.write("            int bl = (bt * iwy + bb * wy) >> 8;\n")
        fh.write("            rr = (rr * 255) / 31;\n")
        fh.write("            gg = (gg * 255) / 63;\n")
        fh.write("            bl = (bl * 255) / 31;\n")
        fh.write("            if (dim_pct > 0) {\n")
        fh.write("                rr = (rr * keep) >> 8;\n")
        fh.write("                gg = (gg * keep) >> 8;\n")
        fh.write("                bl = (bl * keep) >> 8;\n")
        fh.write("            }\n")
        fh.write("            out[x] = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bl;\n")
        fh.write("        }\n")
        fh.write("    }\n")
        fh.write("}\n\n")
        fh.write("#endif /* GUI_MYOS_WALLPAPER_BAKED_H */\n")
    print(f"Wrote {DST_C} and {DST_H} ({OUT_W * OUT_H * 2} bytes raw RGB565, single copy)")

if __name__ == "__main__":
    main()
