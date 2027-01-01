#!/usr/bin/env python3
"""Bake logo.png into compact ARGB32 C arrays in gui/myos_logo_baked.h."""
import os
from PIL import Image

SRC = "logo.png"
DST = "gui/myos_logo_baked.h"

SIZES = [
    ("MYOS_LOGO_SM", 20),
    ("MYOS_LOGO_MD", 56),
    ("MYOS_LOGO_LG", 144),
]

def fit_square(img, sz):
    w, h = img.size
    if w <= 0 or h <= 0:
        return Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    scale = min(sz / w, sz / h)
    nw = max(1, int(round(w * scale)))
    nh = max(1, int(round(h * scale)))
    resized = img.resize((nw, nh), Image.LANCZOS)
    canvas = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    canvas.paste(resized, ((sz - nw) // 2, (sz - nh) // 2), resized)
    return canvas

def emit_array(f, name, img, sz):
    px = list(img.getdata())
    f.write(f"#define {name}_W {sz}\n")
    f.write(f"#define {name}_H {sz}\n")
    f.write(f"static const uint32_t {name.lower()}_data[{sz * sz}] = {{\n")
    for i in range(0, len(px), 8):
        chunk = px[i:i+8]
        vals = []
        for r, g, b, a in chunk:
            argb = (a << 24) | (r << 16) | (g << 8) | b
            vals.append(f"0x{argb:08X}u")
        f.write("    " + ", ".join(vals) + ",\n")
    f.write("};\n\n")

def main():
    img = Image.open(SRC).convert("RGBA")
    bbox = img.getbbox()
    if bbox:
        img = img.crop(bbox)
    os.makedirs(os.path.dirname(DST), exist_ok=True)
    with open(DST, "w") as f:
        f.write("#ifndef GUI_MYOS_LOGO_BAKED_H\n")
        f.write("#define GUI_MYOS_LOGO_BAKED_H\n\n")
        f.write("#include \"../include/types.h\"\n\n")
        f.write("/* Auto-generated from logo.png by tools/bake_logo.py (ARGB32). */\n\n")
        total = 0
        for name, sz in SIZES:
            sq = fit_square(img, sz)
            emit_array(f, name, sq, sz)
            total += sz * sz * 4
        f.write("static inline void myos_logo_blit(uint32_t *dst, int stride_px,\n")
        f.write("                                  int dst_w, int dst_h,\n")
        f.write("                                  int ox, int oy,\n")
        f.write("                                  const uint32_t *src, int sw, int sh) {\n")
        f.write("    if (!dst || !src || stride_px <= 0) return;\n")
        f.write("    for (int y = 0; y < sh; y++) {\n")
        f.write("        int dy = oy + y;\n")
        f.write("        if (dy < 0 || dy >= dst_h) continue;\n")
        f.write("        uint32_t *row = dst + (size_t)dy * (size_t)stride_px;\n")
        f.write("        const uint32_t *srow = src + (size_t)y * (size_t)sw;\n")
        f.write("        for (int x = 0; x < sw; x++) {\n")
        f.write("            int dx = ox + x;\n")
        f.write("            if (dx < 0 || dx >= dst_w) continue;\n")
        f.write("            uint32_t p = srow[x];\n")
        f.write("            uint32_t a = (p >> 24) & 0xFFu;\n")
        f.write("            if (a == 0u) continue;\n")
        f.write("            if (a == 255u) {\n")
        f.write("                row[dx] = p & 0x00FFFFFFu;\n")
        f.write("                continue;\n")
        f.write("            }\n")
        f.write("            uint32_t d = row[dx];\n")
        f.write("            uint32_t ia = 255u - a;\n")
        f.write("            uint32_t r = (((p >> 16) & 0xFFu) * a + ((d >> 16) & 0xFFu) * ia) / 255u;\n")
        f.write("            uint32_t g = (((p >> 8)  & 0xFFu) * a + ((d >> 8)  & 0xFFu) * ia) / 255u;\n")
        f.write("            uint32_t b = ((p & 0xFFu) * a + (d & 0xFFu) * ia) / 255u;\n")
        f.write("            row[dx] = (r << 16) | (g << 8) | b;\n")
        f.write("        }\n")
        f.write("    }\n")
        f.write("}\n\n")
        f.write("static inline void myos_logo_draw_scaled(uint32_t *dst, int stride_px,\n")
        f.write("                                         int dst_w, int dst_h,\n")
        f.write("                                         int ox, int oy, int draw_sz) {\n")
        f.write("    if (!dst || draw_sz <= 0 || stride_px <= 0) return;\n")
        f.write("    const uint32_t *src = myos_logo_md_data;\n")
        f.write("    int sw = MYOS_LOGO_MD_W, sh = MYOS_LOGO_MD_H;\n")
        f.write("    if (draw_sz <= 24) { src = myos_logo_sm_data; sw = MYOS_LOGO_SM_W; sh = MYOS_LOGO_SM_H; }\n")
        f.write("    else if (draw_sz >= 96) { src = myos_logo_lg_data; sw = MYOS_LOGO_LG_W; sh = MYOS_LOGO_LG_H; }\n")
        f.write("    if (draw_sz == sw) {\n")
        f.write("        myos_logo_blit(dst, stride_px, dst_w, dst_h, ox, oy, src, sw, sh);\n")
        f.write("        return;\n")
        f.write("    }\n")
        f.write("    for (int y = 0; y < draw_sz; y++) {\n")
        f.write("        int dy = oy + y;\n")
        f.write("        if (dy < 0 || dy >= dst_h) continue;\n")
        f.write("        int sy = (y * sh) / draw_sz;\n")
        f.write("        uint32_t *row = dst + (size_t)dy * (size_t)stride_px;\n")
        f.write("        const uint32_t *srow = src + (size_t)sy * (size_t)sw;\n")
        f.write("        for (int x = 0; x < draw_sz; x++) {\n")
        f.write("            int dx = ox + x;\n")
        f.write("            if (dx < 0 || dx >= dst_w) continue;\n")
        f.write("            int sx = (x * sw) / draw_sz;\n")
        f.write("            uint32_t p = srow[sx];\n")
        f.write("            uint32_t a = (p >> 24) & 0xFFu;\n")
        f.write("            if (a == 0u) continue;\n")
        f.write("            if (a == 255u) { row[dx] = p & 0x00FFFFFFu; continue; }\n")
        f.write("            uint32_t d = row[dx];\n")
        f.write("            uint32_t ia = 255u - a;\n")
        f.write("            uint32_t r = (((p >> 16) & 0xFFu) * a + ((d >> 16) & 0xFFu) * ia) / 255u;\n")
        f.write("            uint32_t g = (((p >> 8)  & 0xFFu) * a + ((d >> 8)  & 0xFFu) * ia) / 255u;\n")
        f.write("            uint32_t b = ((p & 0xFFu) * a + (d & 0xFFu) * ia) / 255u;\n")
        f.write("            row[dx] = (r << 16) | (g << 8) | b;\n")
        f.write("        }\n")
        f.write("    }\n")
        f.write("}\n\n")
        f.write("#endif /* GUI_MYOS_LOGO_BAKED_H */\n")
    print(f"Wrote {DST} ({total} bytes raw ARGB32 across {len(SIZES)} sizes)")

if __name__ == "__main__":
    main()
