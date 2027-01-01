#!/usr/bin/env python3
"""Bake all 33 PNG icons from icons/ into a single 40x40 ARGB32 C file:
   gui/myos_icons_baked.c + gui/myos_icons_baked.h"""
import os
from PIL import Image

ICON_DIR = "icons"
DST_H = "gui/myos_icons_baked.h"
DST_C = "gui/myos_icons_baked.c"
SZ = 40

# (filename_stem, enum_name)
ICONS = [
    ("about",       "MYOS_ICON_ABOUT"),
    ("archive",     "MYOS_ICON_ARCHIVE"),
    ("browser",     "MYOS_ICON_BROWSER"),
    ("calculator",  "MYOS_ICON_CALCULATOR"),
    ("calendar",    "MYOS_ICON_CALENDAR"),
    ("disk",        "MYOS_ICON_DISK"),
    ("editor",      "MYOS_ICON_EDITOR"),
    ("files",       "MYOS_ICON_FILES"),
    ("help",        "MYOS_ICON_HELP"),
    ("images",      "MYOS_ICON_IMAGES"),
    ("music",       "MYOS_ICON_MUSIC"),
    ("network",     "MYOS_ICON_NETWORK"),
    ("notes",       "MYOS_ICON_NOTES"),
    ("packages",    "MYOS_ICON_PACKAGES"),
    ("power",       "MYOS_ICON_POWER"),
    ("screenshot",  "MYOS_ICON_SCREENSHOT"),
    ("server",      "MYOS_ICON_SERVER"),
    ("settings",    "MYOS_ICON_SETTINGS"),
    ("system",      "MYOS_ICON_SYSTEM"),
    ("terminal",    "MYOS_ICON_TERMINAL"),
    ("video",       "MYOS_ICON_VIDEO"),
    ("2048",        "MYOS_ICON_2048"),
    ("breakout",    "MYOS_ICON_BREAKOUT"),
    ("flappy",      "MYOS_ICON_FLAPPY"),
    ("memory",      "MYOS_ICON_MEMORY"),
    ("minesweeper", "MYOS_ICON_MINESWEEPER"),
    ("pong",        "MYOS_ICON_PONG"),
    ("snake",       "MYOS_ICON_SNAKE"),
    ("solitaire",   "MYOS_ICON_SOLITAIRE"),
    ("sudoku",      "MYOS_ICON_SUDOKU"),
    ("tetris",      "MYOS_ICON_TETRIS"),
    ("tic-tac-toe", "MYOS_ICON_TICTACTOE"),
    ("trash",       "MYOS_ICON_TRASH"),
    ("camera",      "MYOS_ICON_CAMERA"),
]

def fit_icon(path):
    img = Image.open(path).convert("RGBA")
    bbox = img.getbbox()
    if bbox:
        img = img.crop(bbox)
    w, h = img.size
    scale = min(SZ / w, SZ / h)
    nw = max(1, int(round(w * scale)))
    nh = max(1, int(round(h * scale)))
    resized = img.resize((nw, nh), Image.LANCZOS)
    canvas = Image.new("RGBA", (SZ, SZ), (0, 0, 0, 0))
    canvas.paste(resized, ((SZ - nw) // 2, (SZ - nh) // 2), resized)
    return canvas

def main():
    os.makedirs(os.path.dirname(DST_H), exist_ok=True)
    with open(DST_H, "w") as fh:
        fh.write("#ifndef GUI_MYOS_ICONS_BAKED_H\n")
        fh.write("#define GUI_MYOS_ICONS_BAKED_H\n\n")
        fh.write('#include "../include/types.h"\n\n')
        fh.write(f"#define MYOS_ICON_SZ {SZ}\n\n")
        fh.write("typedef enum {\n")
        for _, enum_name in ICONS:
            fh.write(f"    {enum_name},\n")
        fh.write("    MYOS_ICON_COUNT\n")
        fh.write("} myos_icon_id_t;\n\n")
        fh.write("extern const uint32_t myos_icons_data[MYOS_ICON_COUNT][MYOS_ICON_SZ * MYOS_ICON_SZ];\n\n")
        fh.write("void myos_icon_draw_scaled(uint32_t *dst, int stride_px,\n")
        fh.write("                           int dst_w, int dst_h,\n")
        fh.write("                           int ox, int oy, int draw_sz, int icon_id);\n")
        fh.write("int  myos_icon_for_name(const char *name);\n\n")
        fh.write("#endif /* GUI_MYOS_ICONS_BAKED_H */\n")

    total = 0
    with open(DST_C, "w") as fc:
        fc.write('#include "myos_icons_baked.h"\n')
        fc.write('#include "../lib/string.h"\n\n')
        fc.write(f"/* Auto-generated from {ICON_DIR} PNGs by tools/bake_icons.py ({SZ}x{SZ} ARGB32). */\n")
        fc.write("const uint32_t myos_icons_data[MYOS_ICON_COUNT][MYOS_ICON_SZ * MYOS_ICON_SZ] = {\n")
        for stem, enum_name in ICONS:
            path = os.path.join(ICON_DIR, f"{stem}.png")
            im = fit_icon(path)
            px = list(im.getdata())
            fc.write(f"    [{enum_name}] = {{\n")
            for i in range(0, len(px), 8):
                chunk = px[i:i+8]
                vals = [f"0x{(a << 24) | (r << 16) | (g << 8) | b:08X}u" for (r, g, b, a) in chunk]
                fc.write("        " + ", ".join(vals) + ",\n")
            fc.write("    },\n")
            total += SZ * SZ * 4
        fc.write("};\n\n")
        fc.write("""void myos_icon_draw_scaled(uint32_t *dst, int stride_px,
                           int dst_w, int dst_h,
                           int ox, int oy, int draw_sz, int icon_id) {
    if (!dst || stride_px <= 0 || draw_sz <= 0) return;
    if (icon_id < 0 || icon_id >= MYOS_ICON_COUNT) return;
    const uint32_t *src = myos_icons_data[icon_id];
    for (int y = 0; y < draw_sz; y++) {
        int dy = oy + y;
        if (dy < 0 || dy >= dst_h) continue;
        int sy = (y * MYOS_ICON_SZ) / draw_sz;
        uint32_t *row = dst + (size_t)dy * (size_t)stride_px;
        const uint32_t *srow = src + (size_t)sy * MYOS_ICON_SZ;
        for (int x = 0; x < draw_sz; x++) {
            int dx = ox + x;
            if (dx < 0 || dx >= dst_w) continue;
            int sx = (x * MYOS_ICON_SZ) / draw_sz;
            uint32_t p = srow[sx];
            uint32_t a = (p >> 24) & 0xFFu;
            if (a == 0u) continue;
            if (a == 255u) { row[dx] = p & 0x00FFFFFFu; continue; }
            uint32_t d = row[dx];
            uint32_t ia = 255u - a;
            uint32_t r = (((p >> 16) & 0xFFu) * a + ((d >> 16) & 0xFFu) * ia) / 255u;
            uint32_t g = (((p >> 8)  & 0xFFu) * a + ((d >> 8)  & 0xFFu) * ia) / 255u;
            uint32_t b = ((p & 0xFFu) * a + (d & 0xFFu) * ia) / 255u;
            row[dx] = (r << 16) | (g << 8) | b;
        }
    }
}

int myos_icon_for_name(const char *name) {
    if (!name || !name[0]) return -1;
    if (strncasecmp(name, "Terminal", 16) == 0)    return MYOS_ICON_TERMINAL;
    if (strncasecmp(name, "Browser", 16) == 0)     return MYOS_ICON_BROWSER;
    if (strncasecmp(name, "Files", 16) == 0)       return MYOS_ICON_FILES;
    if (strncasecmp(name, "Editor", 16) == 0)      return MYOS_ICON_EDITOR;
    if (strncasecmp(name, "Calculator", 16) == 0)  return MYOS_ICON_CALCULATOR;
    if (strncasecmp(name, "Music", 16) == 0)       return MYOS_ICON_MUSIC;
    if (strncasecmp(name, "Video", 16) == 0)       return MYOS_ICON_VIDEO;
    if (strncasecmp(name, "Settings", 16) == 0)    return MYOS_ICON_SETTINGS;
    if (strncasecmp(name, "System", 16) == 0)      return MYOS_ICON_SYSTEM;
    if (strncasecmp(name, "Help", 16) == 0)        return MYOS_ICON_HELP;
    if (strncasecmp(name, "About", 16) == 0)       return MYOS_ICON_ABOUT;
    if (strncasecmp(name, "Screenshot", 16) == 0)  return MYOS_ICON_SCREENSHOT;
    if (strncasecmp(name, "Notes", 16) == 0)       return MYOS_ICON_NOTES;
    if (strncasecmp(name, "Disk", 16) == 0)        return MYOS_ICON_DISK;
    if (strncasecmp(name, "Packages", 16) == 0)    return MYOS_ICON_PACKAGES;
    if (strncasecmp(name, "Images", 16) == 0)      return MYOS_ICON_IMAGES;
    if (strncasecmp(name, "Calendar", 16) == 0)    return MYOS_ICON_CALENDAR;
    if (strncasecmp(name, "Network", 16) == 0)     return MYOS_ICON_NETWORK;
    if (strncasecmp(name, "Power", 16) == 0)       return MYOS_ICON_POWER;
    if (strncasecmp(name, "Server", 16) == 0)      return MYOS_ICON_SERVER;
    if (strncasecmp(name, "Archive", 16) == 0)     return MYOS_ICON_ARCHIVE;
    if (strncasecmp(name, "Snake", 16) == 0)       return MYOS_ICON_SNAKE;
    if (strncasecmp(name, "Tetris", 16) == 0)      return MYOS_ICON_TETRIS;
    if (strncasecmp(name, "2048", 16) == 0)        return MYOS_ICON_2048;
    if (strncasecmp(name, "Pong", 16) == 0)        return MYOS_ICON_PONG;
    if (strncasecmp(name, "Breakout", 16) == 0)    return MYOS_ICON_BREAKOUT;
    if (strncasecmp(name, "Minesweeper", 16) == 0) return MYOS_ICON_MINESWEEPER;
    if (strncasecmp(name, "Tic-Tac-Toe", 16) == 0) return MYOS_ICON_TICTACTOE;
    if (strncasecmp(name, "Memory", 16) == 0)      return MYOS_ICON_MEMORY;
    if (strncasecmp(name, "Sudoku", 16) == 0)      return MYOS_ICON_SUDOKU;
    if (strncasecmp(name, "Solitaire", 16) == 0)   return MYOS_ICON_SOLITAIRE;
    if (strncasecmp(name, "Flappy", 16) == 0)      return MYOS_ICON_FLAPPY;
    if (strncasecmp(name, "Trash", 16) == 0)       return MYOS_ICON_TRASH;
    if (strncasecmp(name, "Camera", 16) == 0)      return MYOS_ICON_CAMERA;
    return -1;
}
""")
    print(f"Wrote {DST_C} and {DST_H} ({len(ICONS)} icons, {total} bytes raw ARGB32)")

if __name__ == "__main__":
    main()
