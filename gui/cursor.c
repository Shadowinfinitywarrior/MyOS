#include "cursor.h"
#include "theme.h"
#include "../lib/string.h"
#include "../drivers/framebuffer.h"

/* Cursor bitmaps: '#'/'X' = dark outline, '*' = solid white body, '.' = transparent.
 * Each row is exactly CURSOR_W characters. Bodies are opaque and outlines carry
 * a light alpha fringe, which is what keeps the shape readable over any
 * background in both themes. */

/* Classic arrow: white body, dark outline. */
static const char *arrow_shape[CURSOR_H] = {
    "#...........",
    "##..........",
    "#*#.........",
    "#**#........",
    "#***#.......",
    "#****#......",
    "#*****#.....",
    "#******#....",
    "#*******#...",
    "#********#..",
    "#*****####..",
    "#**#**#.....",
    "#*#.#**#....",
    "##..#**#....",
    "#....#**#...",
    ".....#**#...",
    "......##....",
    "............",
    "............",
};

/* Pointing hand: outline around the finger and palm. */
static const char *hand_shape[CURSOR_H] = {
    "....##......",
    "...#**#..#..",
    "...#**#.#*#.",
    "...#**#.#*#.",
    "...#**#.#*#.",
    "...#*******#",
    "..#********#",
    "..#********#",
    "..#********#",
    "...#*******#",
    "...#*******#",
    "...#*******#",
    "...#*******#",
    "...#*******#",
    "..##*******#",
    "..#********#",
    "..#********#",
    ".##********#",
    "............",
};

/* Text I-beam: two serifs top and bottom. */
static const char *ibeam_shape[CURSOR_H] = {
    "....XX..XX..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "...XXXXXX...",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "....X....X..",
    "...XXXXXX...",
    "............",
    "............",
    "............",
};

/* Horizontal double arrow (left/right window edges). */
static const char *resize_h_shape[CURSOR_H] = {
    "............",
    "............",
    "............",
    "............",
    "............",
    "..#......#..",
    ".#*#....#*#.",
    "#**#....#**#",
    "************",
    "************",
    "#**#....#**#",
    ".#*#....#*#.",
    "..#......#..",
    "............",
    "............",
    "............",
    "............",
    "............",
    "............",
};

/* Vertical double arrow (top/bottom window edges). */
static const char *resize_v_shape[CURSOR_H] = {
    "....#**#....",
    "...##**##...",
    "..#******#..",
    "..#******#..",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "..#******#..",
    "..#******#..",
    "...##**##...",
    "....#**#....",
    "............",
};

/* Diagonal double arrow pointing NW/SE. */
static const char *resize_nwse_shape[CURSOR_H] = {
    ".#*#........",
    "#***#.......",
    "#***#.......",
    ".#**#.......",
    "..#**#......",
    "..#**#......",
    "...#**#.....",
    "...#**#.....",
    "....#**#....",
    "....#**#....",
    ".....#**#...",
    ".....#**#...",
    "......#**#..",
    "......#**#..",
    ".......#**#.",
    "......#***#.",
    ".......#**#.",
    ".......#***#",
    "........#*#.",
};

/* Diagonal double arrow pointing NE/SW (mirror of NWSE). */
static const char *resize_nesw_shape[CURSOR_H] = {
    "........#*#.",
    ".......#***#",
    ".......#***#",
    ".......#**#.",
    "......#**#..",
    "......#**#..",
    ".....#**#...",
    ".....#**#...",
    "....#**#....",
    "....#**#....",
    "...#**#.....",
    "...#**#.....",
    "..#**#......",
    "..#**#......",
    ".#**#.......",
    ".#***#......",
    ".#**#.......",
    "#***#.......",
    ".#*#........",
};

/* Four-way move cursor for window drags. */
static const char *move_shape[CURSOR_H] = {
    "....#**#....",
    "...##**##...",
    "..#******#..",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    ".##**##**##.",
    "#**##**##**#",
    "************",
    "************",
    "#**##**##**#",
    ".##**##**##.",
    "...##**##...",
    "...##**##...",
    "...##**##...",
    "..#******#..",
    "...##**##...",
    "....#**#....",
    "............",
};

static const char **shape_for(cursor_shape_t s) {
    switch (s) {
        case CUR_HAND:          return (const char **)hand_shape;
        case CUR_IBEAM:         return (const char **)ibeam_shape;
        case CUR_RESIZE_H:      return (const char **)resize_h_shape;
        case CUR_RESIZE_V:      return (const char **)resize_v_shape;
        case CUR_RESIZE_NWSE:   return (const char **)resize_nwse_shape;
        case CUR_RESIZE_NESW:   return (const char **)resize_nesw_shape;
        case CUR_MOVE:          return (const char **)move_shape;
        case CUR_ARROW:
        default:                return (const char **)arrow_shape;
    }
}

/* Default grab point per shape, so the pointer tip lands where the eye expects
 * (arrow tip, I-beam middle, resize centre) instead of always top-left. */
static void shape_hotspot(cursor_shape_t s, int *hx, int *hy) {
    switch (s) {
        case CUR_HAND:         *hx = 5; *hy = 1;  break;
        case CUR_IBEAM:        *hx = 6; *hy = 8;  break;
        case CUR_RESIZE_H:
        case CUR_RESIZE_V:
        case CUR_RESIZE_NWSE:
        case CUR_RESIZE_NESW:
        case CUR_MOVE:         *hx = 6; *hy = 9;  break;
        case CUR_ARROW:
        default:               *hx = 0; *hy = 0;  break;
    }
}

static cursor_shape_t shape = CUR_ARROW;
static cursor_context_t context = CUR_CTX_NORMAL;
static int hot_x, hot_y;
static bool hot_pinned = false;   /* true once cursor_set_hotspot() is used */
static int last_x = -1, last_y = -1;
static cursor_shape_t drawn_shape = CUR_ARROW;
static int drawn_hx, drawn_hy;

#define UNDER_W (CURSOR_W + 16)
#define UNDER_H (CURSOR_H + 16)
static uint32_t under_cursor[UNDER_H * UNDER_W];
static int under_x = -1, under_y = -1;
static int under_w = 0, under_h = 0;
static bool under_valid = false;

void cursor_init(void) {
    shape = CUR_ARROW;
    context = CUR_CTX_NORMAL;
    hot_x = 0;
    hot_y = 0;
    hot_pinned = false;
    drawn_shape = CUR_ARROW;
    drawn_hx = drawn_hy = 0;
    last_x = last_y = -1;
    under_valid = false;
    memset(under_cursor, 0, sizeof(under_cursor));
}

void cursor_set_shape(cursor_shape_t s) {
    shape = s;
    if (!hot_pinned) {
        int hx, hy;
        shape_hotspot(s, &hx, &hy);
        hot_x = hx;
        hot_y = hy;
    }
}
cursor_shape_t cursor_shape(void) { return shape; }
void cursor_set_hotspot(int x, int y) {
    hot_x = x;
    hot_y = y;
    hot_pinned = true;
}

void cursor_set_context(cursor_context_t ctx) {
    switch (ctx) {
        case CUR_CTX_HAND:        cursor_set_shape(CUR_HAND);        break;
        case CUR_CTX_TEXT:        cursor_set_shape(CUR_IBEAM);       break;
        case CUR_CTX_MOVE:        cursor_set_shape(CUR_MOVE);        break;
        case CUR_CTX_RESIZE_H:    cursor_set_shape(CUR_RESIZE_H);    break;
        case CUR_CTX_RESIZE_V:    cursor_set_shape(CUR_RESIZE_V);    break;
        case CUR_CTX_RESIZE_NWSE: cursor_set_shape(CUR_RESIZE_NWSE); break;
        case CUR_CTX_RESIZE_NESW: cursor_set_shape(CUR_RESIZE_NESW); break;
        case CUR_CTX_NORMAL:
        default:                  cursor_set_shape(CUR_ARROW);       break;
    }
    context = ctx;
}
cursor_context_t cursor_context(void) { return context; }

static inline void put_blend(int x, int y, color_t c, uint32_t alpha, uint32_t *bb, int stride) {
    fb_info_t *info = fb_get_info();
    if (x < 0 || y < 0 || x >= (int)info->width || y >= (int)info->height) return;
    size_t idx = (size_t)y * (size_t)stride + (size_t)x;
    uint32_t dst = bb[idx];
    uint32_t inv = 256 - alpha;
    uint32_t r = (((dst >> 16) & 0xFF) * inv + (((c >> 16) & 0xFF) * alpha)) >> 8;
    uint32_t g = (((dst >> 8) & 0xFF) * inv + (((c >> 8) & 0xFF) * alpha)) >> 8;
    uint32_t b = ((dst & 0xFF) * inv + ((c & 0xFF) * alpha)) >> 8;
    bb[idx] = (r << 16) | (g << 8) | b;
}

void cursor_erase(void) {
    if (!under_valid) return;
    uint32_t *bb = fb_get_backbuffer();
    if (!bb) { under_valid = false; return; }
    int stride = fb_get_stride();
    fb_info_t *info = fb_get_info();
    if (!info) { under_valid = false; return; }

    for (int r = 0; r < under_h; r++) {
        int py = under_y + r;
        if (py < 0 || py >= (int)info->height) continue;
        for (int c = 0; c < under_w; c++) {
            int px = under_x + c;
            if (px < 0 || px >= (int)info->width) continue;
            bb[(size_t)py * (size_t)stride + px] = under_cursor[r * under_w + c];
        }
    }
    fb_add_damage(under_x, under_y, under_w, under_h);
    under_valid = false;
    last_x = last_y = -1;
}

void cursor_draw(void) {
    uint32_t *bb = fb_get_backbuffer();
    if (!bb) return;
    int stride = fb_get_stride();
    fb_info_t *info = fb_get_info();
    if (!info) return;

    int x = input_mouse_x() - hot_x;
    int y = input_mouse_y() - hot_y;

    /* Nothing to do only when the pointer AND the shape/hotspot that was drawn
     * are unchanged: a context switch with a still pointer must still repaint,
     * otherwise the new shape appears only after the next mouse move. */
    if (under_valid && x == last_x && y == last_y &&
        shape == drawn_shape && hot_x == drawn_hx && hot_y == drawn_hy) {
        return;
    }

    if (under_valid) {
        cursor_erase();
    }

    last_x = x;
    last_y = y;
    drawn_shape = shape;
    drawn_hx = hot_x;
    drawn_hy = hot_y;

    int sx = x - 3;
    int sy = y - 3;
    int sw = CURSOR_W + 10;
    int sh = CURSOR_H + 10;
    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sw > (int)info->width) sw = (int)info->width - sx;
    if (sy + sh > (int)info->height) sh = (int)info->height - sy;
    /* Clamp to minimum size rather than returning - cursor must be visible
     * or at least restored to the underlying pixels when at screen edges */
    if (sw <= 0) sw = 1;
    if (sh <= 0) sh = 1;
    if (sw > UNDER_W) sw = UNDER_W;
    if (sh > UNDER_H) sh = UNDER_H;

    under_x = sx;
    under_y = sy;
    under_w = sw;
    under_h = sh;

    for (int r = 0; r < sh; r++) {
        for (int c = 0; c < sw; c++) {
            under_cursor[r * sw + c] = bb[(size_t)(sy + r) * (size_t)stride + (sx + c)];
        }
    }
    under_valid = true;

    const char **map = shape_for(shape);

    /* Soft drop shadow: the shape's silhouette, offset down-right, at low
     * alpha. Two passes (a 1px dilation then the shape) feather the edge.
     * TH_SHADOW is theme-black, so the shadow reads on both palettes. */
    for (int row = 0; row < CURSOR_H; row++) {
        for (int col = 0; col < CURSOR_W; col++) {
            char ch = map[row][col];
            if (ch == '#' || ch == '*' || ch == 'X' || ch == '+') {
                put_blend(x + col + 2, y + row + 3, TH_SHADOW, 90, bb, stride);
            }
            if (row + 1 < CURSOR_H) {
                char dn = map[row + 1][col];
                if (ch == '.' && (dn == '#' || dn == '*' || dn == 'X' || dn == '+'))
                    put_blend(x + col + 2, y + row + 3, TH_SHADOW, 40, bb, stride);
            }
        }
    }

    /* Body: each ASCII pixel is drawn opaque; outline pixels border the
     * transparent area so they get an alpha fringe (a fully exposed tip is the
     * softest, one flush against the body is opaque and crisp). */
    for (int row = 0; row < CURSOR_H; row++) {
        for (int col = 0; col < CURSOR_W; col++) {
            char ch = map[row][col];
            if (ch != '#' && ch != 'X' && ch != '*' && ch != '+') continue;
            color_t c = (ch == '#') ? RGB(0x10, 0x14, 0x1E)
                       : (ch == 'X') ? RGB(0x10, 0x14, 0x1E)
                       : (ch == '*') ? RGB(0xFF, 0xFF, 0xFF)
                                     : RGB(0xD8, 0xDE, 0xE9);
            uint32_t a = 255;
            if (ch == '#' || ch == 'X') {
                /* diagonal-crawl between a shape pixel and its neighbours:
                 * dim the side that borders the transparent area */
                bool left_open = col > 0 && map[row][col - 1] == '.';
                bool right_open = col < CURSOR_W - 1 && map[row][col + 1] == '.';
                bool up_open = row > 0 && map[row - 1][col] == '.';
                bool dn_open = row < CURSOR_H - 1 && map[row + 1][col] == '.';
                int open = (left_open ? 1 : 0) + (right_open ? 1 : 0) +
                           (up_open ? 1 : 0) + (dn_open ? 1 : 0);
                if (open >= 4) a = 140;
                else if (open == 3) a = 200;
                else if (open == 2) a = 255;
            }
            put_blend(x + col, y + row, c, a, bb, stride);
        }
    }
    fb_add_damage(sx, sy, sw, sh);
}
