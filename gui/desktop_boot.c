#include "desktop_boot.h"
#include "desktop.h"
#include "wm.h"
#include "term.h"
#include "cursor.h"
#include "input.h"
#include "theme.h"
#include "text.h"
#include "../kernel/vtty.h"
#include "../drivers/framebuffer.h"
#include "../lib/printf.h"
#include "../kernel/process.h"
#include "../include/c_gui.h"
#include "../graphics/graphics.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "../kernel/archive.h"
#include "../kernel/heap.h"
#include "../lib/string.h"
#include "sample_gif_data.h"

static void demo_put_u32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void demo_put_u16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void demo_write_if_missing(vfs_node_t *dir, const char *name,
                                  const void *data, uint32_t len) {
    if (!dir || (dir->finddir && dir->finddir(dir, name))) return;
    vfs_node_t *f = NULL;
    if (dir->create && dir->create(dir, name, 0644) == 0 && dir->finddir)
        f = dir->finddir(dir, name);
    else
        f = ramfs_create_file(dir, name);
    if (f && f->write) vfs_write(f, 0, len, (const uint8_t *)data);
}

static void media_demo_seed_nova(void) {
    vfs_node_t *dir = vfs_resolve_path("/nova");
    if (!dir) return;

    /* 1. /nova/sample.wav — 1.0s 8000 Hz 8-bit unsigned mono RIFF/WAVE chime */
    if (!dir->finddir || !dir->finddir(dir, "sample.wav")) {
        const uint32_t sr = 8000u;
        const uint32_t samples = 8000u; /* 1.0s = 8044 bytes */
        const uint32_t wav_len = 44u + samples;
        uint8_t *wav = (uint8_t *)kmalloc(wav_len);
        if (wav) {
            memcpy(wav + 0,  "RIFF", 4);
            demo_put_u32le(wav + 4, 36u + samples);
            memcpy(wav + 8,  "WAVEfmt ", 8);
            demo_put_u32le(wav + 16, 16u);
            demo_put_u16le(wav + 20, 1u);   /* PCM */
            demo_put_u16le(wav + 22, 1u);   /* mono */
            demo_put_u32le(wav + 24, sr);
            demo_put_u32le(wav + 28, sr);   /* byte rate */
            demo_put_u16le(wav + 32, 1u);   /* block align */
            demo_put_u16le(wav + 34, 8u);   /* bits/sample */
            memcpy(wav + 36, "data", 4);
            demo_put_u32le(wav + 40, samples);

            /* Integer triangle arpeggio: C5 (523), E5 (659), G5 (784), C6 (1047) */
            static const uint32_t freqs[4] = { 523u, 659u, 784u, 1047u };
            for (uint32_t i = 0; i < samples; i++) {
                uint32_t note = i / 2000u;
                if (note > 3u) note = 3u;
                uint32_t pos_in_note = i % 2000u;
                uint32_t period = sr / freqs[note];
                uint32_t phase = i % (period ? period : 1u);
                int tri = (phase < period / 2u)
                    ? (int)((phase * 255u) / (period / 2u))
                    : (int)(((period - phase) * 255u) / (period / 2u));
                int env = (pos_in_note < 1800u) ? 180 : (int)(((2000u - pos_in_note) * 180u) / 200u);
                int s = 128 + ((tri - 128) * env) / 256;
                if (s < 0) s = 0;
                if (s > 255) s = 255;
                wav[44u + i] = (uint8_t)s;
            }
            demo_write_if_missing(dir, "sample.wav", wav, wav_len);
            kfree(wav);
        }
    }

    /* 2. /nova/sample.gif — 32x32 4-frame looping GIF89a (479 bytes) */
    demo_write_if_missing(dir, "sample.gif", g_sample_gif_data, (uint32_t)sizeof(g_sample_gif_data));

    /* 3. /nova/sample.tar.gz — created from a tiny readme file if missing */
    static const char readme[] = "MyOS sample archive.\nOpen in Archive Manager or run: tar -ztf /nova/sample.tar.gz\n";
    demo_write_if_missing(dir, "readme.txt", readme, (uint32_t)(sizeof(readme) - 1u));
    if (!dir->finddir || !dir->finddir(dir, "sample.tar.gz")) {
        char msg[128];
        msg[0] = '\0';
        (void)archive_create("/nova/sample.tar.gz", "/nova/readme.txt", ARCHIVE_FMT_TAR_GZ, msg, sizeof(msg));
    }

    kprintf("[MEDIA_DEMO] seeded /nova/sample.{wav,gif,tar.gz}\n");
}

/* Bring up the graphical session.
 *
 * Called once, after the framebuffer, keyboard and mouse are initialised. It
 * sets up the window manager, opens the first windows, and hands control to
 * the desktop loop. Processes already running (the init/spawned shell) are
 * bound to the boot terminal, so they keep writing to serial/VGA exactly as
 * before; only windows opened from here get their own terminals.
 */

/* Entry point for the desktop kernel process. Running the compositor as a
 * proper kernel process (rather than straight on the boot context's stack) is
 * what lets it share the CPU with the ring-3 shell: the shell's window only
 * repaints because the scheduler keeps round-robining back into here. */
static void desktop_main(void) {
    kprintf("[DESKTOP] desktop_main entered!\n");
    desktop_run();
}

/* Desktop boot - uses the C GUI engine for rendering, window management, and the desktop shell.
 * C window manager and desktop are deprecated but kept for compatibility. */
void desktop_boot(void) {
    fb_info_t *fb = fb_get_info();
    if (!fb || fb->width == 0 || fb->height == 0) {
        kprintf("[GUI] No framebuffer; staying on the text console.\n");
        return;
    }
    if (!fb_get_backbuffer()) {
        kprintf("[GUI] No back buffer; staying on the text console.\n");
        return;
    }
    /* Seed the built-in browser test pages (M3 verification content). */
    extern void nsfetch_seed_test_pages(void);
    nsfetch_seed_test_pages();
    media_demo_seed_nova();

    kprintf("[GUI] Starting desktop at %ux%u\n", fb->width, fb->height);

    /* Initialize the GUI engine */
    c_gui_init(fb->width, fb->height);
    c_gui_set_framebuffer(fb_get_backbuffer(), fb->width, fb->height, fb->pitch);

    /* Initialize fonts from C baked font data */
    extern const uint16_t *ui_gw_ptr;
    extern const uint16_t *ui_gh_ptr;
    extern const int8_t *ui_xo_ptr;
    extern const int8_t *ui_yo_ptr;
    extern const uint16_t *ui_xa_ptr;
    extern const uint32_t *ui_bo_ptr;
    extern const uint8_t *ui_bitmap_ptr;
    extern const uint32_t ui_bitmap_size;
    
    extern const uint16_t *mono_gw_ptr;
    extern const uint16_t *mono_gh_ptr;
    extern const int8_t *mono_xo_ptr;
    extern const int8_t *mono_yo_ptr;
    extern const uint16_t *mono_xa_ptr;
    extern const uint32_t *mono_bo_ptr;
    extern const uint8_t *mono_bitmap_ptr;
    extern const uint32_t mono_bitmap_size;
    
    extern const uint16_t *ubold_gw_ptr;
    extern const uint16_t *ubold_gh_ptr;
    extern const int8_t *ubold_xo_ptr;
    extern const int8_t *ubold_yo_ptr;
    extern const uint16_t *ubold_xa_ptr;
    extern const uint32_t *ubold_bo_ptr;
    extern const uint8_t *ubold_bitmap_ptr;
    extern const uint32_t ubold_bitmap_size;
    
    extern const uint16_t *blocks_gw_ptr;
    extern const uint16_t *blocks_gh_ptr;
    extern const int8_t *blocks_xo_ptr;
    extern const int8_t *blocks_yo_ptr;
    extern const uint16_t *blocks_xa_ptr;
    extern const uint32_t *blocks_bo_ptr;
    extern const uint8_t *blocks_bitmap_ptr;
    extern const uint32_t blocks_bitmap_size;
    
    c_gui_init_fonts(
        ui_gw_ptr, ui_gh_ptr, ui_xo_ptr, ui_yo_ptr, ui_xa_ptr, ui_bo_ptr, ui_bitmap_ptr, ui_bitmap_size,
        mono_gw_ptr, mono_gh_ptr, mono_xo_ptr, mono_yo_ptr, mono_xa_ptr, mono_bo_ptr, mono_bitmap_ptr, mono_bitmap_size,
        ubold_gw_ptr, ubold_gh_ptr, ubold_xo_ptr, ubold_yo_ptr, ubold_xa_ptr, ubold_bo_ptr, ubold_bitmap_ptr, ubold_bitmap_size,
        blocks_gw_ptr, blocks_gh_ptr, blocks_xo_ptr, blocks_yo_ptr, blocks_xa_ptr, blocks_bo_ptr, blocks_bitmap_ptr, blocks_bitmap_size
    );

    /* Initialize C cursor (still used for drawing) */
    cursor_init();

    /* Initialize C window manager (for legacy app compatibility) */
    wm_init((int)fb->width, (int)fb->height);

    /* Pure black boot splash with the baked MyOS logo + subtle progress bar. */
    {
        uint32_t *bb = fb_get_backbuffer();
        int sw = (int)fb->width;
        int sh = (int)fb->height;
        int stride = fb_get_stride();
        if (bb && sw > 0 && sh > 0 && stride > 0) {
            for (int y = 0; y < sh; y++) {
                uint32_t *row = bb + (size_t)y * (size_t)stride;
                for (int x = 0; x < sw; x++) row[x] = 0x000000u;
            }
            int icon_sz = 144;
            int ix = (sw - icon_sz) / 2;
            int iy = (sh - icon_sz) / 2 - 28;
            gfx_draw_app_icon(bb, stride, sw, sh, ix, iy, icon_sz, GFX_ICON_MYOS);

            /* Subtle neutral progress bar */
            int bar_w = 180, bar_h = 4;
            int bx = (sw - bar_w) / 2;
            int by = iy + icon_sz + 24;
            for (int y = by; y < by + bar_h; y++) {
                if (y < 0 || y >= sh) continue;
                uint32_t *row = bb + (size_t)y * (size_t)stride;
                for (int x = bx; x < bx + bar_w; x++) {
                    if (x < 0 || x >= sw) continue;
                    row[x] = (x < bx + bar_w / 2) ? 0xECECECu : 0x262626u;
                }
            }
            const baked_font_t *fu = font_ui();
            if (fu) {
                const char *sub = "Starting MyOS...";
                int lw = text_width(fu, sub);
                text_draw_bb(bb, stride, fu, (sw - lw) / 2, by + 14,
                             sub, 0x808080u);
            }
            fb_flush_all();
        }
    }

    /* Initialize C desktop for shell elements (taskbar, icons, menu) - deprecated */
    desktop_init((int)fb->width, (int)fb->height);

    /* Boot with a clean desktop: no windows are opened automatically. Apps
     * are one click away on the desktop icons, the dock, or the Start menu. */

    kprintf("[GUI] Desktop running with %d windows\n", wm_window_count());

    /* The boot console stops mirroring to the framebuffer from here; the
     * desktop owns the screen. */
    process_t *desk = process_create_kernel("desktop", desktop_main);
    if (!desk) {
        kprintf("[GUI] could not create desktop process; running inline.\n");
        desktop_run();
        return;
    }

    /* The scheduler will start right after init_phases_main() returns and
     * alternate the desktop process with userspace tasks. */
}