/* gui/media_player.c — Real Music Player (+ Synth tab) & Video Player
 *
 * Strictly freestanding, 64-bit, integer math only (no float/double).
 * Reuses audio/codec.c for WAV/RAW PCM/MIDI parsing, integer sample-rate
 * conversion, tone estimation, waveform bars, and AVI/RLE8/GIF/MYV/PPM video
 * decoding. Routes audio to AC'97 (if present) or PC Speaker tone
 * approximation fallback.
 */

#include "media_player.h"
#include "theme.h"
#include "text.h"
#include "surface.h"
#include "wm.h"
#include "util.h"
#include "widgets/widget.h"
#include "../audio/codec.h"
#include "../fs/vfs.h"
#include "../kernel/heap.h"
#include "../kernel/timer.h"
#include "../drivers/ac97.h"
#include "../drivers/speaker.h"
#include "../lib/string.h"
#include "../lib/printf.h"

#define MUSIC_TITLE "Music Player"
#define VIDEO_TITLE "Video Player"

#define MP_PATH_MAX      160
#define MP_PLAYLIST_MAX  32
#define MP_MAX_FILE_SIZE (8u * 1024u * 1024u) /* 8 MiB safety cap */
#define MP_PCM_CHUNK_FR  2048u

/* ---- Shared integer helpers ---------------------------------------------- */

static color_t mp_mix(color_t a, color_t b, int pct) {
    if (pct <= 0) return a;
    if (pct >= 100) return b;
    int inv = 100 - pct;
    int r = (int)(((a >> 16) & 0xFF) * inv + ((b >> 16) & 0xFF) * pct) / 100;
    int g = (int)(((a >> 8)  & 0xFF) * inv + ((b >> 8)  & 0xFF) * pct) / 100;
    int bl = (int)((a & 0xFF) * inv + (b & 0xFF) * pct) / 100;
    return RGB(r, g, bl);
}

static color_t mp_on_color(color_t bg) {
    int r = (bg >> 16) & 0xFF;
    int g = (bg >> 8)  & 0xFF;
    int b = bg & 0xFF;
    int lum = (r * 299 + g * 587 + b * 114) / 1000;
    return (lum >= 150) ? RGB(0x1E, 0x1E, 0x1E) : RGB(0xF6, 0xF5, 0xF4);
}

static void mp_strcpy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    while (src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static const char *mp_basename(const char *path) {
    if (!path) return "";
    const char *last = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/') last = p + 1;
    }
    return last;
}

static void mp_fmt_time(uint32_t ms, char *out, size_t cap) {
    uint32_t sec = ms / 1000u;
    uint32_t min = sec / 60u;
    sec %= 60u;
    if (min >= 60u) {
        uint32_t hr = min / 60u;
        min %= 60u;
        snprintf(out, cap, "%u:%02u:%02u", (unsigned)hr, (unsigned)min, (unsigned)sec);
    } else {
        snprintf(out, cap, "%u:%02u", (unsigned)min, (unsigned)sec);
    }
}

static uint8_t *mp_read_vfs_file(const char *path, uint32_t *out_size, char *err, size_t err_cap) {
    if (out_size) *out_size = 0;
    if (!path || !path[0]) {
        mp_strcpy(err, err_cap, "Empty path");
        return NULL;
    }
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node) {
        snprintf(err, err_cap, "File not found: %s", path);
        return NULL;
    }
    if (node->flags & VFS_DIRECTORY) {
        snprintf(err, err_cap, "Path is a directory: %s", path);
        return NULL;
    }
    if (node->length == 0) {
        snprintf(err, err_cap, "File is empty: %s", path);
        return NULL;
    }
    if (node->length > MP_MAX_FILE_SIZE) {
        snprintf(err, err_cap, "File too large (%u bytes, max 8 MiB)", (unsigned)node->length);
        return NULL;
    }
    uint32_t sz = (uint32_t)node->length;
    uint8_t *buf = (uint8_t *)kmalloc(sz);
    if (!buf) {
        mp_strcpy(err, err_cap, "Out of memory");
        return NULL;
    }
    uint32_t got = 0;
    while (got < sz) {
        int n = vfs_read(node, got, sz - got, buf + got);
        if (n <= 0) break;
        got += (uint32_t)n;
    }
    if (got == 0) {
        kfree(buf);
        snprintf(err, err_cap, "Read failed: %s", path);
        return NULL;
    }
    if (out_size) *out_size = got;
    return buf;
}

/* Simple integer LCG for shuffle */
static uint32_t mp_rng_state = 0x13579BDFu;
static uint32_t mp_rand(void) {
    mp_rng_state = mp_rng_state * 1664525u + 1013904223u;
    return mp_rng_state ^ timer_get_ms();
}

static bool mp_rect_hit(const rect_t *r, int x, int y) {
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

/* ==========================================================================
 * MUSIC PLAYER (Player tab + Synth piano tab)
 * ========================================================================== */

static const struct {
    const char *label;
    uint32_t    freq;
    bool        is_black;
} mp_piano_keys[17] = {
    { "C4",  262, false },
    { "C#4", 277, true  },
    { "D4",  294, false },
    { "D#4", 311, true  },
    { "E4",  330, false },
    { "F4",  349, false },
    { "F#4", 370, true  },
    { "G4",  392, false },
    { "G#4", 415, true  },
    { "A4",  440, false },
    { "A#4", 466, true  },
    { "B4",  494, false },
    { "C5",  523, false },
    { "C#5", 554, true  },
    { "D5",  587, false },
    { "D#5", 622, true  },
    { "E5",  659, false },
};

typedef struct {
    wm_window_t    *win;
    int             tab;             /* 0 = Player, 1 = Synth */

    /* Open bar widgets */
    wg_widget_t     root;
    wg_textfield_t  path_field;
    wg_button_t     btn_open;
    wg_button_t     btn_scan;

    /* Playlist */
    char            playlist[MP_PLAYLIST_MAX][MP_PATH_MAX];
    int             playlist_count;
    int             cur_idx;

    /* Loaded audio track */
    uint8_t        *raw_buf;
    uint32_t        raw_size;
    audio_track_t   track;
    bool            has_track;
    bool            unsupported;
    char            unsupported_msg[96];
    char            status[120];
    int             status_kind;     /* 0 info, 1 ok, 2 warn/err */

    /* Transport & mixer */
    bool            playing;
    bool            paused;
    bool            repeat;
    bool            shuffle;
    bool            muted;
    int             volume;          /* 0..100 */
    uint32_t        pos_ms;
    uint32_t        last_tick_ms;
    uint32_t        last_tone_ms;
    uint32_t        last_tone_hz;
    uint32_t        pcm_cursor;      /* frame index for AC97 conversion */
    uint8_t         vis_bars[CODEC_VIS_BARS];

    /* Synth tab state */
    int             hover_key;
    char            last_note[24];
} music_state_t;

static music_state_t g_music;

static void music_unload(music_state_t *st) {
    if (st->playing || st->paused) {
        ac97_stop();
        speaker_off();
    }
    st->playing = false;
    st->paused = false;
    st->pos_ms = 0;
    st->pcm_cursor = 0;
    st->last_tone_hz = 0;
    st->last_tone_ms = 0;
    st->has_track = false;
    st->unsupported = false;
    st->unsupported_msg[0] = '\0';
    memset(st->vis_bars, 0, sizeof(st->vis_bars));
    codec_audio_free(&st->track);
    if (st->raw_buf) {
        kfree(st->raw_buf);
        st->raw_buf = NULL;
    }
    st->raw_size = 0;
}

static void music_playlist_add(music_state_t *st, const char *path) {
    if (!path || !path[0]) return;
    for (int i = 0; i < st->playlist_count; i++) {
        if (strcmp(st->playlist[i], path) == 0) return;
    }
    if (st->playlist_count >= MP_PLAYLIST_MAX) return;
    mp_strcpy(st->playlist[st->playlist_count], MP_PATH_MAX, path);
    st->playlist_count++;
}

static void music_scan_dir(music_state_t *st, const char *dir_path) {
    vfs_node_t *dir = vfs_resolve_path(dir_path);
    if (!dir || !(dir->flags & VFS_DIRECTORY) || !dir->readdir) return;
    for (uint32_t i = 0; i < 64u; i++) {
        vfs_node_t *de = dir->readdir(dir, i);
        if (!de) break;
        if (de->name[0] == '\0' || strcmp(de->name, ".") == 0 || strcmp(de->name, "..") == 0) {
            continue;
        }
        if (codec_is_audio_filename(de->name)) {
            char full[MP_PATH_MAX];
            if (strcmp(dir_path, "/") == 0) {
                snprintf(full, sizeof(full), "/%s", de->name);
            } else {
                snprintf(full, sizeof(full), "%s/%s", dir_path, de->name);
            }
            music_playlist_add(st, full);
        }
    }
}

static void music_scan_defaults(music_state_t *st) {
    music_scan_dir(st, "/home");
    music_scan_dir(st, "/nova");
    music_scan_dir(st, "/");
}

static bool music_load_file(music_state_t *st, const char *path) {
    music_unload(st);
    if (!path || !path[0]) {
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), "Enter a file path (e.g. /home/track.wav)");
        return false;
    }
    /* If user entered a folder, scan it into the playlist */
    vfs_node_t *node = vfs_resolve_path(path);
    if (node && (node->flags & VFS_DIRECTORY)) {
        int before = st->playlist_count;
        music_scan_dir(st, path);
        st->status_kind = 1;
        snprintf(st->status, sizeof(st->status), "Scanned %s (+%d audio files)",
                 path, st->playlist_count - before);
        return true;
    }

    char err[120];
    uint32_t sz = 0;
    uint8_t *buf = mp_read_vfs_file(path, &sz, err, sizeof(err));
    if (!buf) {
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), err);
        return false;
    }

    media_probe_t probe;
    codec_probe(buf, sz, path, &probe);
    if (!probe.supported && probe.kind == MEDIA_UNSUPPORTED) {
        st->raw_buf = buf;
        st->raw_size = sz;
        st->unsupported = true;
        snprintf(st->unsupported_msg, sizeof(st->unsupported_msg),
                 "Unsupported codec: %s (%s)", probe.format_name, probe.detail);
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), st->unsupported_msg);
        music_playlist_add(st, path);
        return false;
    }

    int rc = CODEC_ERR_INVALID;
    if (probe.kind == MEDIA_AUDIO_WAV) {
        rc = codec_parse_wav(buf, sz, &st->track);
    } else if (probe.kind == MEDIA_AUDIO_MIDI) {
        rc = codec_parse_midi(buf, sz, &st->track);
    } else if (probe.kind == MEDIA_AUDIO_PCM) {
        rc = codec_load_raw_pcm(buf, sz, 22050u, 1u, 16u, &st->track);
    } else {
        /* Try WAV first, then fallback to raw 8-bit 8kHz mono? Better be honest. */
        rc = codec_parse_wav(buf, sz, &st->track);
        if (rc != CODEC_OK) {
            rc = codec_parse_midi(buf, sz, &st->track);
        }
    }

    if (rc != CODEC_OK) {
        kfree(buf);
        st->unsupported = true;
        snprintf(st->unsupported_msg, sizeof(st->unsupported_msg),
                 "Unsupported or corrupt audio: %s", mp_basename(path));
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), st->unsupported_msg);
        return false;
    }

    st->raw_buf = buf;
    st->raw_size = sz;
    st->has_track = true;
    st->pos_ms = 0;
    st->pcm_cursor = 0;
    st->last_tick_ms = timer_get_ms();
    music_playlist_add(st, path);
    for (int i = 0; i < st->playlist_count; i++) {
        if (strcmp(st->playlist[i], path) == 0) {
            st->cur_idx = i;
            break;
        }
    }
    wg_textfield_set(&st->path_field, path);
    codec_extract_waveform_bars(&st->track, 0, 200, st->vis_bars);
    st->status_kind = 1;
    snprintf(st->status, sizeof(st->status), "Loaded: %s (%s)",
             mp_basename(path), st->track.format_str);
    return true;
}

static void music_play(music_state_t *st) {
    if (!st->has_track) {
        if (st->playlist_count > 0) {
            int idx = (st->cur_idx >= 0 && st->cur_idx < st->playlist_count) ? st->cur_idx : 0;
            if (!music_load_file(st, st->playlist[idx])) return;
        } else {
            st->status_kind = 2;
            mp_strcpy(st->status, sizeof(st->status), "No track loaded — open a WAV/PCM/MIDI file");
            return;
        }
    }
    st->playing = true;
    st->paused = false;
    st->last_tick_ms = timer_get_ms();
    st->last_tone_ms = 0;
    sound_set_volume(st->muted ? 0 : st->volume);
    st->status_kind = 1;
    snprintf(st->status, sizeof(st->status), "Playing: %s",
             (st->cur_idx >= 0 && st->cur_idx < st->playlist_count)
                 ? mp_basename(st->playlist[st->cur_idx]) : "track");
}

static void music_pause(music_state_t *st) {
    if (!st->playing) return;
    st->playing = false;
    st->paused = true;
    ac97_stop();
    speaker_off();
    st->status_kind = 0;
    mp_strcpy(st->status, sizeof(st->status), "Paused");
}

static void music_stop(music_state_t *st) {
    st->playing = false;
    st->paused = false;
    st->pos_ms = 0;
    st->pcm_cursor = 0;
    st->last_tone_hz = 0;
    ac97_stop();
    speaker_off();
    if (st->has_track) {
        codec_extract_waveform_bars(&st->track, 0, 200, st->vis_bars);
    } else {
        memset(st->vis_bars, 0, sizeof(st->vis_bars));
    }
    st->status_kind = 0;
    mp_strcpy(st->status, sizeof(st->status), "Stopped");
}

static void music_step_track(music_state_t *st, int dir) {
    if (st->playlist_count <= 0) return;
    int next = st->cur_idx;
    if (st->shuffle && st->playlist_count > 1) {
        int r = (int)(mp_rand() % (uint32_t)st->playlist_count);
        if (r == next) r = (r + 1) % st->playlist_count;
        next = r;
    } else {
        next += dir;
        if (next < 0) next = st->playlist_count - 1;
        if (next >= st->playlist_count) next = 0;
    }
    st->cur_idx = next;
    bool was_playing = st->playing;
    if (music_load_file(st, st->playlist[next]) && was_playing) {
        music_play(st);
    }
}

static void music_field_noop(wg_widget_t *w, void *ud) {
    (void)w; (void)ud;
}

static void music_open_click(wg_widget_t *w, void *ud) {
    (void)w;
    music_state_t *st = (music_state_t *)ud;
    if (!st) return;
    music_load_file(st, wg_textfield_text(&st->path_field));
    if (st->win) wm_invalidate(st->win);
}

static void music_scan_click(wg_widget_t *w, void *ud) {
    (void)w;
    music_state_t *st = (music_state_t *)ud;
    if (!st) return;
    int before = st->playlist_count;
    music_scan_defaults(st);
    st->status_kind = 1;
    snprintf(st->status, sizeof(st->status), "Scanned /home, /nova, / (+%d, total %d)",
             st->playlist_count - before, st->playlist_count);
    if (st->win) wm_invalidate(st->win);
}

static void music_tick(void) {
    music_state_t *st = &g_music;
    if (!st->win || !st->playing || !st->has_track) return;

    uint32_t now = timer_get_ms();
    uint32_t dt = (uint32_t)(now - st->last_tick_ms);
    if (dt < 25u) return;
    if (dt > 500u) dt = 500u;
    st->last_tick_ms = now;
    st->pos_ms += dt;

    if (st->track.duration_ms > 0 && st->pos_ms >= st->track.duration_ms) {
        if (st->repeat) {
            st->pos_ms = 0;
            st->pcm_cursor = 0;
        } else if (st->playlist_count > 1) {
            music_step_track(st, 1);
            if (st->win) wm_invalidate(st->win);
            return;
        } else {
            music_stop(st);
            if (st->win) wm_invalidate(st->win);
            return;
        }
    }

    /* Update live integer waveform bars */
    codec_extract_waveform_bars(&st->track, st->pos_ms, 180u, st->vis_bars);

    /* Route audio output using integer sample-rate conversion / tone fallback */
    if (!st->muted && st->volume > 0) {
        if (st->track.kind == MEDIA_AUDIO_MIDI) {
            uint32_t hz = codec_midi_freq_at(&st->track, st->pos_ms);
            if (hz > 0 && hz != st->last_tone_hz) {
                st->last_tone_hz = hz;
                sound_play_tone(hz, 120u);
            } else if (hz == 0 && st->last_tone_hz != 0) {
                st->last_tone_hz = 0;
                speaker_off();
            }
        } else if (st->track.sample_rate > 0 && st->track.num_frames > 0) {
            uint32_t cur_frame = (uint32_t)(((uint64_t)st->pos_ms * st->track.sample_rate) / 1000u);
            if (cur_frame >= st->track.num_frames) cur_frame = st->track.num_frames - 1u;

            if (ac97_is_available() && (uint32_t)(now - st->last_tone_ms) >= 40u) {
                /* Convert small chunk to 48 kHz stereo S16 via pure integer math */
                static int16_t conv_lr[256 * 2];
                uint32_t out_fr = codec_convert_pcm_s16_stereo(&st->track, cur_frame,
                                                               48000u, conv_lr, 256u);
                if (out_fr > 0) {
                    /* Down-mix U8 mono slice for ac97_play() fallback signature */
                    static uint8_t u8_buf[256];
                    for (uint32_t i = 0; i < out_fr; i++) {
                        int32_t m = ((int32_t)conv_lr[i * 2] + (int32_t)conv_lr[i * 2 + 1]) / 2;
                        m = (m * st->volume) / 100;
                        u8_buf[i] = codec_s16_to_u8((int16_t)m);
                    }
                    ac97_play(u8_buf, out_fr, 48000u);
                }
                st->last_tone_ms = now;
            } else if ((uint32_t)(now - st->last_tone_ms) >= 90u) {
                /* PC Speaker tone-approximation fallback in default QEMU */
                uint32_t win_fr = st->track.sample_rate / 20u;
                if (win_fr < 64u) win_fr = 64u;
                if (win_fr > 4096u) win_fr = 4096u;
                uint32_t hz = codec_estimate_tone_hz(&st->track, cur_frame, win_fr);
                if (hz >= 60u && hz <= 4000u) {
                    speaker_beep_async(hz, 95u);
                    st->last_tone_hz = hz;
                } else {
                    speaker_off();
                    st->last_tone_hz = 0;
                }
                st->last_tone_ms = now;
            }
        }
    }

    if (st->win) wm_invalidate(st->win);
}

static void music_paint_player_tab(music_state_t *st, surface_t *s, const rect_t *c) {
    int pad = 12;
    int inner_w = c->w - pad * 2;
    color_t on_acc = mp_on_color(TH_ACCENT_PRIMARY);

    /* Open bar */
    int bar_y = c->y + 44;
    st->path_field.w.r = rect_make(c->x + pad, bar_y, inner_w - 148, 26);
    st->btn_open.w.r   = rect_make(c->x + pad + inner_w - 142, bar_y, 68, 26);
    st->btn_scan.w.r   = rect_make(c->x + pad + inner_w - 68,  bar_y, 68, 26);
    wg_paint(&st->root, s);

    /* Main split: Left = Now Playing + Visualizer, Right = Playlist */
    int split_y = bar_y + 34;
    int split_h = c->h - (split_y - c->y) - 102;
    if (split_h < 120) split_h = 120;
    int right_w = 195;
    int left_w = inner_w - right_w - 10;
    if (left_w < 220) {
        right_w = inner_w / 3;
        left_w = inner_w - right_w - 10;
    }

    rect_t left_card = { c->x + pad, split_y, left_w, split_h };
    surface_rounded_fill(s, &left_card, 6, TH_SURFACE);
    surface_rounded_outline(s, &left_card, 6, TH_BORDER, 1);

    /* Backend badge */
    const char *be = ac97_is_available() ? "Backend: AC'97 (48 kHz int resample)"
                                         : "Backend: PC Speaker (tone approx)";
    text_draw_fit(s, font_ui(), left_card.x + 12, left_card.y + 8,
                  be, left_card.w - 24, TH_TEXT_MUTED);

    /* Track title & metadata */
    const char *title = (st->has_track && st->cur_idx >= 0 && st->cur_idx < st->playlist_count)
                        ? mp_basename(st->playlist[st->cur_idx])
                        : (st->unsupported ? "Unsupported Format" : "No Track Loaded");
    text_draw_fit(s, font_bold(), left_card.x + 12, left_card.y + 28,
                  title, left_card.w - 24, TH_TEXT_PRIMARY);

    if (st->unsupported) {
        rect_t ban = { left_card.x + 12, left_card.y + 52, left_card.w - 24, 34 };
        surface_rounded_fill(s, &ban, 4, mp_mix(ui_theme.danger, TH_SURFACE, 20));
        surface_rounded_outline(s, &ban, 4, ui_theme.danger, 1);
        text_draw_fit(s, font_ui(), ban.x + 8, ban.y + 9,
                      st->unsupported_msg, ban.w - 16, ui_theme.danger);
    } else if (st->has_track) {
        char dur_s[16];
        mp_fmt_time(st->track.duration_ms, dur_s, sizeof(dur_s));
        char meta[96];
        if (st->track.kind == MEDIA_AUDIO_MIDI) {
            snprintf(meta, sizeof(meta), "%s  |  %u notes  |  %s",
                     st->track.format_str, (unsigned)st->track.event_count, dur_s);
        } else {
            snprintf(meta, sizeof(meta), "%s  |  %u Hz  |  %u ch  |  %u-bit  |  %s",
                     st->track.format_str, (unsigned)st->track.sample_rate,
                     (unsigned)st->track.channels, (unsigned)st->track.bits_per_sample, dur_s);
        }
        text_draw_fit(s, font_ui(), left_card.x + 12, left_card.y + 50,
                      meta, left_card.w - 24, TH_TEXT_SECONDARY);
    } else {
        text_draw_fit(s, font_ui(), left_card.x + 12, left_card.y + 50,
                      "Supports WAV (8/16-bit mono/stereo), RAW PCM, MIDI",
                      left_card.w - 24, TH_TEXT_SECONDARY);
    }

    /* Waveform / bar visualizer */
    int viz_y = left_card.y + 76;
    int viz_h = left_card.h - 88;
    if (viz_h < 44) viz_h = 44;
    rect_t viz = { left_card.x + 12, viz_y, left_card.w - 24, viz_h };
    surface_rounded_fill(s, &viz, 4, TH_BG_DEEP);
    surface_rounded_outline(s, &viz, 4, TH_BORDER, 1);

    if (!st->has_track && !st->unsupported) {
        const char *em = "No audio loaded — select from Queue or click Open";
        int ew = text_width(font_ui(), em);
        text_draw_fit(s, font_ui(), viz.x + (viz.w > ew ? (viz.w - ew) / 2 : 12),
                      viz.y + viz.h / 2 - 7, em, viz.w - 24, TH_TEXT_MUTED);
    } else {
        int gap = 3;
        int bar_w = (viz.w - 16 - (CODEC_VIS_BARS - 1) * gap) / CODEC_VIS_BARS;
        if (bar_w < 3) bar_w = 3;
        for (int i = 0; i < CODEC_VIS_BARS; i++) {
            int val = st->vis_bars[i];
            int max_bh = viz.h - 14;
            int bh = (val * max_bh) / 100;
            if (bh < 3) bh = 3;
            int bx = viz.x + 8 + i * (bar_w + gap);
            if (bx + bar_w > viz.x + viz.w - 4) break;
            rect_t br = { bx, viz.y + viz.h - 6 - bh, bar_w, bh };
            color_t bc = st->playing ? TH_ACCENT_PRIMARY : mp_mix(TH_ACCENT_PRIMARY, TH_BORDER, 50);
            surface_rounded_fill(s, &br, 2, bc);
        }
    }

    /* Right panel: Playlist queue */
    rect_t right_card = { left_card.x + left_card.w + 10, split_y, right_w, split_h };
    surface_rounded_fill(s, &right_card, 6, TH_SURFACE);
    surface_rounded_outline(s, &right_card, 6, TH_BORDER, 1);
    char pl_hdr[40];
    snprintf(pl_hdr, sizeof(pl_hdr), "Queue (%d)", st->playlist_count);
    text_draw(s, font_bold(), right_card.x + 10, right_card.y + 8, pl_hdr, TH_TEXT_PRIMARY);

    int row_y = right_card.y + 28;
    int row_h = 22;
    int max_rows = (right_card.h - 34) / row_h;
    if (st->playlist_count == 0) {
        text_draw_fit(s, font_ui(), right_card.x + 10, row_y + 4,
                      "No files in queue.", right_card.w - 20, TH_TEXT_MUTED);
        text_draw_fit(s, font_ui(), right_card.x + 10, row_y + 24,
                      "Click Scan or Open.", right_card.w - 20, TH_TEXT_MUTED);
    } else {
        for (int i = 0; i < st->playlist_count && i < max_rows; i++) {
            rect_t rr = { right_card.x + 6, row_y + i * row_h, right_card.w - 12, row_h - 2 };
            bool sel = (i == st->cur_idx);
            if (sel) {
                surface_rounded_fill(s, &rr, 4, TH_SELECTION);
            }
            text_draw_fit(s, sel ? font_bold() : font_ui(),
                          rr.x + 6, rr.y + 3, mp_basename(st->playlist[i]),
                          rr.w - 12, sel ? TH_ACCENT_PRIMARY : TH_TEXT_PRIMARY);
        }
    }

    /* Bottom transport deck */
    int deck_y = split_y + split_h + 10;
    rect_t deck = { c->x + pad, deck_y, inner_w, 64 };
    surface_rounded_fill(s, &deck, 6, TH_SURFACE);
    surface_rounded_outline(s, &deck, 6, TH_BORDER, 1);

    /* Seek bar + time readout */
    char cur_s[16], tot_s[16];
    mp_fmt_time(st->pos_ms, cur_s, sizeof(cur_s));
    mp_fmt_time(st->has_track ? st->track.duration_ms : 0u, tot_s, sizeof(tot_s));
    text_draw(s, font_mono(), deck.x + 10, deck.y + 8, cur_s, TH_TEXT_SECONDARY);
    int tot_w = text_width(font_mono(), tot_s);
    text_draw(s, font_mono(), deck.x + deck.w - 10 - tot_w, deck.y + 8, tot_s, TH_TEXT_SECONDARY);

    rect_t seek = { deck.x + 62, deck.y + 12, deck.w - 124, 8 };
    surface_rounded_fill(s, &seek, 4, TH_BG_DEEP);
    if (st->has_track && st->track.duration_ms > 0) {
        int fw = (int)(((uint64_t)st->pos_ms * (uint32_t)seek.w) / st->track.duration_ms);
        if (fw > seek.w) fw = seek.w;
        if (fw > 0) {
            rect_t sf = { seek.x, seek.y, fw, seek.h };
            surface_rounded_fill(s, &sf, 4, TH_ACCENT_PRIMARY);
        }
    }

    /* Transport buttons */
    int by = deck.y + 30;
    rect_t b_prev = { deck.x + 10,  by, 52, 26 };
    rect_t b_play = { deck.x + 68,  by, 72, 26 };
    rect_t b_stop = { deck.x + 146, by, 54, 26 };
    rect_t b_next = { deck.x + 206, by, 52, 26 };
    rect_t b_rpt  = { deck.x + 266, by, 56, 26 };
    rect_t b_shuf = { deck.x + 328, by, 60, 26 };

    surface_rounded_fill(s, &b_prev, 4, TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_prev, 4, TH_BORDER, 1);
    text_draw(s, font_bold(), b_prev.x + (b_prev.w - text_width(font_bold(), "Prev")) / 2,
              b_prev.y + 6, "Prev", TH_TEXT_PRIMARY);

    surface_rounded_fill(s, &b_play, 4, TH_ACCENT_PRIMARY);
    const char *plbl = st->playing ? "Pause" : "Play";
    text_draw(s, font_bold(), b_play.x + (b_play.w - text_width(font_bold(), plbl)) / 2,
              b_play.y + 6, plbl, on_acc);

    surface_rounded_fill(s, &b_stop, 4, TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_stop, 4, TH_BORDER, 1);
    text_draw(s, font_bold(), b_stop.x + (b_stop.w - text_width(font_bold(), "Stop")) / 2,
              b_stop.y + 6, "Stop", TH_TEXT_PRIMARY);

    surface_rounded_fill(s, &b_next, 4, TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_next, 4, TH_BORDER, 1);
    text_draw(s, font_bold(), b_next.x + (b_next.w - text_width(font_bold(), "Next")) / 2,
              b_next.y + 6, "Next", TH_TEXT_PRIMARY);

    surface_rounded_fill(s, &b_rpt, 4, st->repeat ? TH_ACCENT_PRIMARY : TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_rpt, 4, st->repeat ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
    text_draw(s, font_ui(), b_rpt.x + (b_rpt.w - text_width(font_ui(), "Repeat")) / 2,
              b_rpt.y + 6, "Repeat", st->repeat ? on_acc : TH_TEXT_SECONDARY);

    surface_rounded_fill(s, &b_shuf, 4, st->shuffle ? TH_ACCENT_PRIMARY : TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_shuf, 4, st->shuffle ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
    text_draw(s, font_ui(), b_shuf.x + (b_shuf.w - text_width(font_ui(), "Shuffle")) / 2,
              b_shuf.y + 6, "Shuffle", st->shuffle ? on_acc : TH_TEXT_SECONDARY);

    /* Volume + Mute on right side of transport deck */
    int vol_right = deck.x + deck.w - 10;
    rect_t vol_bar = { vol_right - 88, by + 9, 88, 8 };
    rect_t b_mute  = { vol_bar.x - 56, by, 50, 26 };
    if (b_mute.x > b_shuf.x + b_shuf.w + 8) {
        surface_rounded_fill(s, &b_mute, 4, st->muted ? ui_theme.warning : TH_SURFACE_ALT);
        surface_rounded_outline(s, &b_mute, 4, TH_BORDER, 1);
        text_draw(s, font_ui(), b_mute.x + 9, b_mute.y + 6,
                  st->muted ? "Muted" : "Mute", st->muted ? mp_on_color(ui_theme.warning) : TH_TEXT_PRIMARY);

        surface_rounded_fill(s, &vol_bar, 4, TH_BG_DEEP);
        int eff = st->muted ? 0 : st->volume;
        int vw = (eff * vol_bar.w) / 100;
        if (vw > 0) {
            rect_t vf = { vol_bar.x, vol_bar.y, vw, vol_bar.h };
            surface_rounded_fill(s, &vf, 4, TH_ACCENT_PRIMARY);
        }
    }

    /* Status line */
    color_t sc = (st->status_kind == 2) ? ui_theme.danger
               : (st->status_kind == 1) ? ui_theme.success
               : TH_TEXT_MUTED;
    text_draw_fit(s, font_ui(), c->x + pad, deck_y + 70, st->status, inner_w, sc);
}

static void music_paint_synth_tab(music_state_t *st, surface_t *s, const rect_t *c) {
    int pad = 12;
    int inner_w = c->w - pad * 2;
    color_t on_acc = mp_on_color(TH_ACCENT_PRIMARY);

    rect_t top = { c->x + pad, c->y + 46, inner_w, 40 };
    surface_rounded_fill(s, &top, 6, TH_SURFACE);
    surface_rounded_outline(s, &top, 6, TH_BORDER, 1);

    rect_t b_chime = { top.x + 10,  top.y + 7, 84, 26 };
    rect_t b_scale = { top.x + 102, top.y + 7, 84, 26 };
    rect_t b_fan   = { top.x + 194, top.y + 7, 90, 26 };
    rect_t b_stop  = { top.x + 292, top.y + 7, 70, 26 };

    surface_rounded_fill(s, &b_chime, 4, TH_ACCENT_PRIMARY);
    surface_rounded_fill(s, &b_scale, 4, TH_ACCENT_PRIMARY);
    surface_rounded_fill(s, &b_fan,   4, TH_ACCENT_PRIMARY);
    surface_rounded_fill(s, &b_stop,  4, TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_stop, 4, TH_BORDER, 1);

    text_draw(s, font_bold(), b_chime.x + 18, b_chime.y + 6, "Chime", on_acc);
    text_draw(s, font_bold(), b_scale.x + 20, b_scale.y + 6, "Scale", on_acc);
    text_draw(s, font_bold(), b_fan.x + 16,   b_fan.y + 6,   "Fanfare", on_acc);
    text_draw(s, font_bold(), b_stop.x + 18,  b_stop.y + 6,  "Stop", TH_TEXT_PRIMARY);

    if (st->last_note[0]) {
        text_draw_fit(s, font_mono(), b_stop.x + b_stop.w + 14, top.y + 12,
                      st->last_note, top.x + top.w - (b_stop.x + b_stop.w + 20),
                      TH_TEXT_SECONDARY);
    }

    /* Piano Keyboard (10 white keys + 7 black keys) */
    int white_count = 10;
    int kw = inner_w / white_count;
    int ky = c->y + 102;
    int kh = c->h - 126;
    if (kh < 120) kh = 120;
    if (kh > 220) kh = 220;

    int wi = 0;
    for (int k = 0; k < 17; k++) {
        if (mp_piano_keys[k].is_black) continue;
        rect_t wr = { c->x + pad + wi * kw, ky, kw - 2, kh };
        color_t key_white = RGB(0xEC, 0xEC, 0xEC);
        color_t wc = (st->hover_key == k)
                     ? mp_mix(key_white, TH_ACCENT_PRIMARY, 28)
                     : key_white;
        surface_rounded_fill(s, &wr, 4, wc);
        surface_rounded_outline(s, &wr, 4, TH_BORDER, 1);
        text_draw(s, font_bold(), wr.x + wr.w / 2 - 8, wr.y + wr.h - 22,
                  mp_piano_keys[k].label, RGB(0x24, 0x24, 0x24));
        wi++;
    }
    wi = 0;
    for (int k = 0; k < 17; k++) {
        if (!mp_piano_keys[k].is_black) { wi++; continue; }
        int bw = (kw * 60) / 100;
        int bh = (kh * 60) / 100;
        rect_t br = { c->x + pad + wi * kw - bw / 2 - 1, ky, bw, bh };
        color_t bc = (st->hover_key == k) ? TH_ACCENT_PRIMARY : RGB(0x2A, 0x2A, 0x2A);
        surface_rounded_fill(s, &br, 3, bc);
    }
}

static void music_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    music_state_t *st = (music_state_t *)w->user;
    if (!st) return;
    surface_fill_rect(s, c, TH_BG_DEEP);

    /* Tab bar */
    rect_t t_player = { c->x + 12, c->y + 10, 96, 26 };
    rect_t t_synth  = { c->x + 114, c->y + 10, 96, 26 };
    color_t on_acc = mp_on_color(TH_ACCENT_PRIMARY);

    surface_rounded_fill(s, &t_player, 5, st->tab == 0 ? TH_ACCENT_PRIMARY : TH_SURFACE);
    surface_rounded_outline(s, &t_player, 5, st->tab == 0 ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
    text_draw(s, font_bold(), t_player.x + 22, t_player.y + 6, "Player",
              st->tab == 0 ? on_acc : TH_TEXT_SECONDARY);

    surface_rounded_fill(s, &t_synth, 5, st->tab == 1 ? TH_ACCENT_PRIMARY : TH_SURFACE);
    surface_rounded_outline(s, &t_synth, 5, st->tab == 1 ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
    text_draw(s, font_bold(), t_synth.x + 24, t_synth.y + 6, "Synth",
              st->tab == 1 ? on_acc : TH_TEXT_SECONDARY);

    if (st->tab == 0) {
        music_paint_player_tab(st, s, c);
    } else {
        music_paint_synth_tab(st, s, c);
    }
}

static bool music_event(wm_window_t *w, const gui_event_t *e) {
    music_state_t *st = (music_state_t *)w->user;
    if (!st || !e) return false;
    const rect_t *c = &w->client;

    if (st->tab == 0 && wg_event(&st->root, e)) {
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ENTER && st->path_field.w.focused) {
            music_load_file(st, wg_textfield_text(&st->path_field));
        }
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_SPACE && st->tab == 0 && !st->path_field.w.focused) {
        if (st->playing) music_pause(st);
        else music_play(st);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_MOVE && st->tab == 1) {
        int pad = 12, inner_w = c->w - pad * 2;
        int kw = inner_w / 10, ky = c->y + 102;
        int kh = c->h - 126;
        if (kh < 120) kh = 120;
        if (kh > 220) kh = 220;
        int hit = -1, wi = 0;
        for (int k = 0; k < 17; k++) {
            if (!mp_piano_keys[k].is_black) { wi++; continue; }
            int bw = (kw * 60) / 100, bh = (kh * 60) / 100;
            rect_t br = { c->x + pad + wi * kw - bw / 2 - 1, ky, bw, bh };
            if (mp_rect_hit(&br, e->x, e->y)) { hit = k; break; }
        }
        if (hit < 0) {
            wi = 0;
            for (int k = 0; k < 17; k++) {
                if (mp_piano_keys[k].is_black) continue;
                rect_t wr = { c->x + pad + wi * kw, ky, kw - 2, kh };
                if (mp_rect_hit(&wr, e->x, e->y)) { hit = k; break; }
                wi++;
            }
        }
        if (hit != st->hover_key) {
            st->hover_key = hit;
            wm_invalidate(w);
        }
        return false;
    }

    if (e->type != EV_MOUSE_DOWN || e->button != 0) return false;

    /* Tab hits */
    rect_t t_player = { c->x + 12, c->y + 10, 96, 26 };
    rect_t t_synth  = { c->x + 114, c->y + 10, 96, 26 };
    if (mp_rect_hit(&t_player, e->x, e->y)) { st->tab = 0; wm_invalidate(w); return true; }
    if (mp_rect_hit(&t_synth,  e->x, e->y)) { st->tab = 1; wm_invalidate(w); return true; }

    int pad = 12, inner_w = c->w - pad * 2;
    if (st->tab == 1) {
        rect_t top = { c->x + pad, c->y + 46, inner_w, 40 };
        rect_t b_chime = { top.x + 10,  top.y + 7, 84, 26 };
        rect_t b_scale = { top.x + 102, top.y + 7, 84, 26 };
        rect_t b_fan   = { top.x + 194, top.y + 7, 90, 26 };
        rect_t b_stop  = { top.x + 292, top.y + 7, 70, 26 };
        if (mp_rect_hit(&b_chime, e->x, e->y)) { sound_play_chime(); mp_strcpy(st->last_note, sizeof(st->last_note), "Chime"); wm_invalidate(w); return true; }
        if (mp_rect_hit(&b_scale, e->x, e->y)) {
            uint32_t sc[8] = { 262, 294, 330, 349, 392, 440, 494, 523 };
            for (int i = 0; i < 8; i++) sound_play_tone(sc[i], 85u);
            mp_strcpy(st->last_note, sizeof(st->last_note), "C-major scale");
            wm_invalidate(w);
            return true;
        }
        if (mp_rect_hit(&b_fan, e->x, e->y)) {
            sound_play_tone(392, 80); sound_play_tone(523, 80);
            sound_play_tone(659, 80); sound_play_tone(784, 150);
            mp_strcpy(st->last_note, sizeof(st->last_note), "Fanfare");
            wm_invalidate(w);
            return true;
        }
        if (mp_rect_hit(&b_stop, e->x, e->y)) {
            ac97_stop(); speaker_off();
            mp_strcpy(st->last_note, sizeof(st->last_note), "Stopped");
            wm_invalidate(w);
            return true;
        }
        /* Piano keys */
        int kw = inner_w / 10, ky = c->y + 102;
        int kh = c->h - 126;
        if (kh < 120) kh = 120;
        if (kh > 220) kh = 220;
        int hit = -1, wi = 0;
        for (int k = 0; k < 17; k++) {
            if (!mp_piano_keys[k].is_black) { wi++; continue; }
            int bw = (kw * 60) / 100, bh = (kh * 60) / 100;
            rect_t br = { c->x + pad + wi * kw - bw / 2 - 1, ky, bw, bh };
            if (mp_rect_hit(&br, e->x, e->y)) { hit = k; break; }
        }
        if (hit < 0) {
            wi = 0;
            for (int k = 0; k < 17; k++) {
                if (mp_piano_keys[k].is_black) continue;
                rect_t wr = { c->x + pad + wi * kw, ky, kw - 2, kh };
                if (mp_rect_hit(&wr, e->x, e->y)) { hit = k; break; }
                wi++;
            }
        }
        if (hit >= 0) {
            sound_play_tone(mp_piano_keys[hit].freq, 180u);
            snprintf(st->last_note, sizeof(st->last_note), "%s (%u Hz)",
                     mp_piano_keys[hit].label, (unsigned)mp_piano_keys[hit].freq);
            wm_invalidate(w);
            return true;
        }
        return false;
    }

    /* Player tab hits */
    int bar_y = c->y + 44;
    int split_y = bar_y + 34;
    int split_h = c->h - (split_y - c->y) - 102;
    if (split_h < 120) split_h = 120;
    int right_w = 195;
    int left_w = inner_w - right_w - 10;
    if (left_w < 220) {
        right_w = inner_w / 3;
        left_w = inner_w - right_w - 10;
    }
    rect_t right_card = { c->x + pad + left_w + 10, split_y, right_w, split_h };
    int row_y = right_card.y + 28;
    int row_h = 22;
    int max_rows = (right_card.h - 34) / row_h;
    for (int i = 0; i < st->playlist_count && i < max_rows; i++) {
        rect_t rr = { right_card.x + 6, row_y + i * row_h, right_card.w - 12, row_h - 2 };
        if (mp_rect_hit(&rr, e->x, e->y)) {
            st->cur_idx = i;
            if (music_load_file(st, st->playlist[i])) {
                music_play(st);
            }
            wm_invalidate(w);
            return true;
        }
    }

    int deck_y = split_y + split_h + 10;
    rect_t deck = { c->x + pad, deck_y, inner_w, 64 };
    rect_t seek = { deck.x + 62, deck.y + 10, deck.w - 124, 14 };
    if (mp_rect_hit(&seek, e->x, e->y) && st->has_track && st->track.duration_ms > 0) {
        uint32_t rel = (uint32_t)(e->x - seek.x);
        st->pos_ms = (uint32_t)(((uint64_t)rel * st->track.duration_ms) / (uint32_t)seek.w);
        codec_extract_waveform_bars(&st->track, st->pos_ms, 180u, st->vis_bars);
        wm_invalidate(w);
        return true;
    }

    int by = deck.y + 30;
    rect_t b_prev = { deck.x + 10,  by, 52, 26 };
    rect_t b_play = { deck.x + 68,  by, 72, 26 };
    rect_t b_stop = { deck.x + 146, by, 54, 26 };
    rect_t b_next = { deck.x + 206, by, 52, 26 };
    rect_t b_rpt  = { deck.x + 266, by, 56, 26 };
    rect_t b_shuf = { deck.x + 328, by, 60, 26 };
    int vol_right = deck.x + deck.w - 10;
    rect_t vol_bar = { vol_right - 88, by + 6, 88, 14 };
    rect_t b_mute  = { vol_bar.x - 56, by, 50, 26 };

    if (mp_rect_hit(&b_prev, e->x, e->y)) { music_step_track(st, -1); wm_invalidate(w); return true; }
    if (mp_rect_hit(&b_play, e->x, e->y)) {
        if (st->playing) music_pause(st); else music_play(st);
        wm_invalidate(w);
        return true;
    }
    if (mp_rect_hit(&b_stop, e->x, e->y)) { music_stop(st); wm_invalidate(w); return true; }
    if (mp_rect_hit(&b_next, e->x, e->y)) { music_step_track(st, 1); wm_invalidate(w); return true; }
    if (mp_rect_hit(&b_rpt,  e->x, e->y)) { st->repeat = !st->repeat; wm_invalidate(w); return true; }
    if (mp_rect_hit(&b_shuf, e->x, e->y)) { st->shuffle = !st->shuffle; wm_invalidate(w); return true; }
    if (b_mute.x > b_shuf.x + b_shuf.w + 8) {
        if (mp_rect_hit(&b_mute, e->x, e->y)) {
            st->muted = !st->muted;
            sound_set_volume(st->muted ? 0 : st->volume);
            wm_invalidate(w);
            return true;
        }
        if (mp_rect_hit(&vol_bar, e->x, e->y)) {
            st->volume = ((e->x - vol_bar.x) * 100) / vol_bar.w;
            if (st->volume < 0) st->volume = 0;
            if (st->volume > 100) st->volume = 100;
            st->muted = (st->volume == 0);
            sound_set_volume(st->volume);
            wm_invalidate(w);
            return true;
        }
    }
    return false;
}

static void music_on_close(wm_window_t *w) {
    music_state_t *st = (music_state_t *)w->user;
    if (!st) return;
    music_unload(st);
    st->win = NULL;
}

void app_open_music(void) {
    wm_window_t *existing = wm_find(MUSIC_TITLE);
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create(MUSIC_TITLE, 140, 76, 660, 440);
    if (!w) return;

    music_state_t *st = &g_music;
    memset(st, 0, sizeof(*st));
    st->win = w;
    st->cur_idx = -1;
    st->hover_key = -1;
    st->volume = 80;
    mp_strcpy(st->status, sizeof(st->status), "Ready — Open a WAV, RAW PCM, or MIDI file");

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_textfield_init(&st->path_field, rect_make(0, 0, 1, 1),
                      "/home/track.wav", music_field_noop, st);
    wg_button_init(&st->btn_open, rect_make(0, 0, 68, 26), "Open",
                   music_open_click, st);
    wg_button_init(&st->btn_scan, rect_make(0, 0, 68, 26), "Scan",
                   music_scan_click, st);
    wg_add(&st->root, &st->path_field.w);
    wg_add(&st->root, &st->btn_open.w);
    wg_add(&st->root, &st->btn_scan.w);

    music_scan_defaults(st);
    w->user = st;
    w->paint = music_paint;
    w->event = music_event;
    w->on_close = music_on_close;
}

void app_open_music_path(const char *path) {
    app_open_music();
    wm_window_t *w = wm_find(MUSIC_TITLE);
    if (!w || !w->user || !path || !path[0]) return;
    music_state_t *st = (music_state_t *)w->user;
    st->tab = 0;
    if (music_load_file(st, path)) {
        music_play(st);
    }
    wm_focus(w);
    wm_invalidate(w);
}

/* ==========================================================================
 * VIDEO PLAYER (AVI RGB/RLE8, animated GIF, raw RGB .myv/.ppm)
 * ========================================================================== */

typedef struct {
    wm_window_t    *win;
    wg_widget_t     root;
    wg_textfield_t  path_field;
    wg_button_t     btn_open;

    uint8_t        *raw_buf;
    uint32_t        raw_size;
    video_stream_t  vs;
    bool            has_video;
    bool            unsupported;
    char            unsupported_msg[128];
    char            cur_path[MP_PATH_MAX];
    char            status[120];
    int             status_kind;

    bool            playing;
    bool            loop;
    bool            fullscreen_fit; /* true = stretch/fill viewport, false = aspect fit */
    uint32_t        pos_ms;
    uint32_t        last_tick_ms;
} video_state_t;

static video_state_t g_video;

static void video_unload(video_state_t *st) {
    st->playing = false;
    st->pos_ms = 0;
    st->has_video = false;
    st->unsupported = false;
    st->unsupported_msg[0] = '\0';
    st->cur_path[0] = '\0';
    codec_video_free(&st->vs);
    if (st->raw_buf) {
        kfree(st->raw_buf);
        st->raw_buf = NULL;
    }
    st->raw_size = 0;
}

static bool video_load_file(video_state_t *st, const char *path) {
    video_unload(st);
    if (!path || !path[0]) {
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), "Enter a video path (.avi, .gif, .myv, .ppm)");
        return false;
    }

    char err[128];
    uint32_t sz = 0;
    uint8_t *buf = mp_read_vfs_file(path, &sz, err, sizeof(err));
    if (!buf) {
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), err);
        return false;
    }

    mp_strcpy(st->cur_path, sizeof(st->cur_path), path);
    wg_textfield_set(&st->path_field, path);

    media_probe_t probe;
    codec_probe(buf, sz, path, &probe);
    if (!probe.supported) {
        st->raw_buf = buf;
        st->raw_size = sz;
        st->unsupported = true;
        snprintf(st->unsupported_msg, sizeof(st->unsupported_msg),
                 "Unsupported codec: %s — %s", probe.format_name, probe.detail);
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), st->unsupported_msg);
        return false;
    }

    int rc = codec_video_open(buf, sz, path, &st->vs, err, sizeof(err));
    if (rc != CODEC_OK) {
        st->raw_buf = buf;
        st->raw_size = sz;
        st->unsupported = true;
        if (err[0]) {
            snprintf(st->unsupported_msg, sizeof(st->unsupported_msg),
                     "Unsupported codec: %s", err);
        } else {
            snprintf(st->unsupported_msg, sizeof(st->unsupported_msg),
                     "Unsupported codec or invalid video: %s", mp_basename(path));
        }
        st->status_kind = 2;
        mp_strcpy(st->status, sizeof(st->status), st->unsupported_msg);
        return false;
    }

    st->raw_buf = buf;
    st->raw_size = sz;
    st->has_video = true;
    st->pos_ms = 0;
    st->last_tick_ms = timer_get_ms();
    codec_video_decode_frame(&st->vs, 0u);
    st->status_kind = 1;
    snprintf(st->status, sizeof(st->status), "Loaded %s (%ux%u, %u frames)",
             st->vs.codec_name, (unsigned)st->vs.width,
             (unsigned)st->vs.height, (unsigned)st->vs.frame_count);
    return true;
}

static void video_open_click(wg_widget_t *w, void *ud) {
    (void)w;
    video_state_t *st = (video_state_t *)ud;
    if (!st) return;
    video_load_file(st, wg_textfield_text(&st->path_field));
    if (st->win) wm_invalidate(st->win);
}

static void video_tick(void) {
    video_state_t *st = &g_video;
    if (!st->win || !st->playing || !st->has_video) return;

    uint32_t now = timer_get_ms();
    uint32_t dt = (uint32_t)(now - st->last_tick_ms);
    if (dt < 16u) return;
    if (dt > 500u) dt = 500u;
    st->last_tick_ms = now;
    st->pos_ms += dt;

    if (st->vs.duration_ms > 0 && st->pos_ms >= st->vs.duration_ms) {
        if (st->loop) {
            st->pos_ms %= st->vs.duration_ms;
        } else {
            st->pos_ms = st->vs.duration_ms;
            st->playing = false;
        }
    }

    int fi = codec_video_frame_at_ms(&st->vs, st->pos_ms);
    if (fi >= 0 && fi != st->vs.cur_index) {
        codec_video_decode_frame(&st->vs, (uint32_t)fi);
        if (st->win) wm_invalidate(st->win);
    }
}

static void video_blit_frame(surface_t *s, const rect_t *vp,
                             const video_stream_t *vs, bool stretch) {
    if (!s || !vp || !vs || !vs->cur_frame || vs->width == 0 || vs->height == 0) return;
    if (vp->w <= 0 || vp->h <= 0) return;

    int dw = vp->w;
    int dh = vp->h;
    int ox = vp->x;
    int oy = vp->y;

    if (!stretch) {
        /* Integer aspect-ratio fit */
        uint32_t w_by_h = ((uint32_t)vp->h * vs->width) / vs->height;
        if ((int)w_by_h <= vp->w) {
            dw = (int)w_by_h;
            dh = vp->h;
        } else {
            dw = vp->w;
            dh = (int)(((uint32_t)vp->w * vs->height) / vs->width);
        }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        ox = vp->x + (vp->w - dw) / 2;
        oy = vp->y + (vp->h - dh) / 2;
    }

    for (int y = 0; y < dh; y++) {
        int dy = oy + y;
        if (dy < 0 || dy >= s->h) continue;
        uint32_t sy = ((uint32_t)y * vs->height) / (uint32_t)dh;
        if (sy >= vs->height) sy = vs->height - 1u;
        const uint32_t *src_row = vs->cur_frame + sy * vs->width;
        uint32_t *dst_row = (uint32_t *)((uint8_t *)s->pixels + dy * s->pitch);
        for (int x = 0; x < dw; x++) {
            int dx = ox + x;
            if (dx < 0 || dx >= s->w) continue;
            uint32_t sx = ((uint32_t)x * vs->width) / (uint32_t)dw;
            if (sx >= vs->width) sx = vs->width - 1u;
            dst_row[dx] = src_row[sx];
        }
    }
}

static void video_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    video_state_t *st = (video_state_t *)w->user;
    if (!st) return;
    surface_fill_rect(s, c, TH_BG_DEEP);

    int pad = 12;
    int inner_w = c->w - pad * 2;
    color_t on_acc = mp_on_color(TH_ACCENT_PRIMARY);

    /* Open bar */
    st->path_field.w.r = rect_make(c->x + pad, c->y + 10, inner_w - 76, 26);
    st->btn_open.w.r   = rect_make(c->x + pad + inner_w - 68, c->y + 10, 68, 26);
    wg_paint(&st->root, s);

    /* Viewport */
    int vp_y = c->y + 44;
    int vp_h = c->h - 140;
    if (vp_h < 120) vp_h = 120;
    rect_t vp = { c->x + pad, vp_y, inner_w, vp_h };
    color_t stage_bg = ui_theme_is_dark() ? TH_BG_DEEP : RGB(0x1E, 0x1E, 0x1E);
    color_t stage_fg = RGB(0xEC, 0xEC, 0xEC);
    color_t stage_mu = RGB(0x9A, 0x9A, 0x9A);
    surface_rounded_fill(s, &vp, 6, stage_bg);
    surface_rounded_outline(s, &vp, 6, TH_BORDER, 1);

    if (st->unsupported) {
        rect_t ban = { vp.x + 24, vp.y + vp.h / 2 - 36, vp.w - 48, 72 };
        surface_rounded_fill(s, &ban, 6, mp_mix(ui_theme.danger, stage_bg, 22));
        surface_rounded_outline(s, &ban, 6, ui_theme.danger, 1);
        text_draw(s, font_bold(), ban.x + 16, ban.y + 14,
                  "Unsupported Codec", ui_theme.danger);
        text_draw_fit(s, font_ui(), ban.x + 16, ban.y + 38,
                      st->unsupported_msg, ban.w - 32, stage_fg);
    } else if (st->has_video && st->vs.cur_frame) {
        rect_t inner_vp = { vp.x + 2, vp.y + 2, vp.w - 4, vp.h - 4 };
        video_blit_frame(s, &inner_vp, &st->vs, st->fullscreen_fit);
    } else {
        const char *m1 = "Open an AVI (RGB/RLE8), animated GIF, .myv, or .ppm video";
        const char *m2 = "H.264 / HEVC / AV1 / VP9 / MP4 / MKV show an honest unsupported notice";
        int w1 = text_width(font_bold(), m1);
        int w2 = text_width(font_ui(), m2);
        text_draw_fit(s, font_bold(), vp.x + (vp.w > w1 ? (vp.w - w1) / 2 : 12),
                      vp.y + vp.h / 2 - 14, m1, vp.w - 24, stage_fg);
        text_draw_fit(s, font_ui(), vp.x + (vp.w > w2 ? (vp.w - w2) / 2 : 12),
                      vp.y + vp.h / 2 + 8, m2, vp.w - 24, stage_mu);
    }

    /* Transport deck */
    int deck_y = vp_y + vp_h + 10;
    rect_t deck = { c->x + pad, deck_y, inner_w, 64 };
    surface_rounded_fill(s, &deck, 6, TH_SURFACE);
    surface_rounded_outline(s, &deck, 6, TH_BORDER, 1);

    char cur_s[16], tot_s[16];
    mp_fmt_time(st->pos_ms, cur_s, sizeof(cur_s));
    mp_fmt_time(st->has_video ? st->vs.duration_ms : 0u, tot_s, sizeof(tot_s));
    text_draw(s, font_mono(), deck.x + 10, deck.y + 8, cur_s, TH_TEXT_SECONDARY);
    int tw = text_width(font_mono(), tot_s);
    text_draw(s, font_mono(), deck.x + deck.w - 10 - tw, deck.y + 8, tot_s, TH_TEXT_SECONDARY);

    rect_t seek = { deck.x + 62, deck.y + 12, deck.w - 124, 8 };
    surface_rounded_fill(s, &seek, 4, TH_BG_DEEP);
    if (st->has_video && st->vs.duration_ms > 0) {
        int fw = (int)(((uint64_t)st->pos_ms * (uint32_t)seek.w) / st->vs.duration_ms);
        if (fw > seek.w) fw = seek.w;
        if (fw > 0) {
            rect_t sf = { seek.x, seek.y, fw, seek.h };
            surface_rounded_fill(s, &sf, 4, TH_ACCENT_PRIMARY);
        }
    }

    int by = deck.y + 30;
    rect_t b_play = { deck.x + 10,  by, 74, 26 };
    rect_t b_stop = { deck.x + 90,  by, 56, 26 };
    rect_t b_loop = { deck.x + 152, by, 58, 26 };
    rect_t b_fit  = { deck.x + 216, by, 72, 26 };

    surface_rounded_fill(s, &b_play, 4, TH_ACCENT_PRIMARY);
    text_draw(s, font_bold(), b_play.x + (st->playing ? 16 : 20), b_play.y + 6,
              st->playing ? "Pause" : "Play", on_acc);

    surface_rounded_fill(s, &b_stop, 4, TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_stop, 4, TH_BORDER, 1);
    text_draw(s, font_bold(), b_stop.x + 13, b_stop.y + 6, "Stop", TH_TEXT_PRIMARY);

    surface_rounded_fill(s, &b_loop, 4, st->loop ? TH_ACCENT_PRIMARY : TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_loop, 4, st->loop ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
    text_draw(s, font_ui(), b_loop.x + 14, b_loop.y + 6, "Loop",
              st->loop ? on_acc : TH_TEXT_SECONDARY);

    surface_rounded_fill(s, &b_fit, 4, st->fullscreen_fit ? TH_ACCENT_PRIMARY : TH_SURFACE_ALT);
    surface_rounded_outline(s, &b_fit, 4, st->fullscreen_fit ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
    text_draw(s, font_ui(), b_fit.x + (st->fullscreen_fit ? 18 : 13), b_fit.y + 6,
              st->fullscreen_fit ? "Full" : "Fit", st->fullscreen_fit ? on_acc : TH_TEXT_SECONDARY);

    /* FPS & frame readout */
    if (st->has_video) {
        char info[64];
        int fps = (st->vs.fps > 0) ? (int)st->vs.fps
                : (st->vs.duration_ms > 0 ? (int)((st->vs.frame_count * 1000u) / st->vs.duration_ms) : 0);
        snprintf(info, sizeof(info), "%s | %u FPS | F %d/%u",
                 st->vs.codec_name, (unsigned)fps,
                 st->vs.cur_index + 1, (unsigned)st->vs.frame_count);
        text_draw_fit(s, font_mono(), b_fit.x + b_fit.w + 14, by + 6,
                      info, deck.x + deck.w - (b_fit.x + b_fit.w + 22), TH_TEXT_SECONDARY);
    }

    color_t sc = (st->status_kind == 2) ? ui_theme.danger
               : (st->status_kind == 1) ? ui_theme.success
               : TH_TEXT_MUTED;
    text_draw_fit(s, font_ui(), c->x + pad, deck_y + 70, st->status, inner_w, sc);
}

static bool video_event(wm_window_t *w, const gui_event_t *e) {
    video_state_t *st = (video_state_t *)w->user;
    if (!st || !e) return false;
    const rect_t *c = &w->client;

    if (wg_event(&st->root, e)) {
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ENTER && st->path_field.w.focused) {
            video_load_file(st, wg_textfield_text(&st->path_field));
        }
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_SPACE && !st->path_field.w.focused) {
        if (st->has_video) {
            st->playing = !st->playing;
            st->last_tick_ms = timer_get_ms();
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type != EV_MOUSE_DOWN || e->button != 0) return false;

    int pad = 12, inner_w = c->w - pad * 2;
    int vp_y = c->y + 44;
    int vp_h = c->h - 140;
    if (vp_h < 120) vp_h = 120;
    int deck_y = vp_y + vp_h + 10;
    rect_t deck = { c->x + pad, deck_y, inner_w, 64 };
    rect_t seek = { deck.x + 62, deck.y + 10, deck.w - 124, 14 };

    if (mp_rect_hit(&seek, e->x, e->y) && st->has_video && st->vs.duration_ms > 0) {
        uint32_t rel = (uint32_t)(e->x - seek.x);
        st->pos_ms = (uint32_t)(((uint64_t)rel * st->vs.duration_ms) / (uint32_t)seek.w);
        int fi = codec_video_frame_at_ms(&st->vs, st->pos_ms);
        if (fi >= 0) codec_video_decode_frame(&st->vs, (uint32_t)fi);
        wm_invalidate(w);
        return true;
    }

    int by = deck.y + 30;
    rect_t b_play = { deck.x + 10,  by, 74, 26 };
    rect_t b_stop = { deck.x + 90,  by, 56, 26 };
    rect_t b_loop = { deck.x + 152, by, 58, 26 };
    rect_t b_fit  = { deck.x + 216, by, 72, 26 };

    if (mp_rect_hit(&b_play, e->x, e->y)) {
        if (st->has_video) {
            st->playing = !st->playing;
            st->last_tick_ms = timer_get_ms();
        }
        wm_invalidate(w);
        return true;
    }
    if (mp_rect_hit(&b_stop, e->x, e->y)) {
        st->playing = false;
        st->pos_ms = 0;
        if (st->has_video) codec_video_decode_frame(&st->vs, 0u);
        wm_invalidate(w);
        return true;
    }
    if (mp_rect_hit(&b_loop, e->x, e->y)) { st->loop = !st->loop; wm_invalidate(w); return true; }
    if (mp_rect_hit(&b_fit,  e->x, e->y)) {
        st->fullscreen_fit = !st->fullscreen_fit;
        wm_toggle_maximize(w);
        wm_invalidate(w);
        return true;
    }
    return false;
}

static void video_on_close(wm_window_t *w) {
    video_state_t *st = (video_state_t *)w->user;
    if (!st) return;
    video_unload(st);
    st->win = NULL;
}

void app_open_video(void) {
    wm_window_t *existing = wm_find(VIDEO_TITLE);
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create(VIDEO_TITLE, 168, 72, 660, 480);
    if (!w) return;

    video_state_t *st = &g_video;
    memset(st, 0, sizeof(*st));
    st->win = w;
    st->loop = true;
    mp_strcpy(st->status, sizeof(st->status), "Ready — Open an AVI, GIF, .myv, or .ppm video");

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_textfield_init(&st->path_field, rect_make(0, 0, 1, 1),
                      "/home/clip.avi", music_field_noop, st);
    wg_button_init(&st->btn_open, rect_make(0, 0, 68, 26), "Open",
                   video_open_click, st);
    wg_add(&st->root, &st->path_field.w);
    wg_add(&st->root, &st->btn_open.w);

    w->user = st;
    w->paint = video_paint;
    w->event = video_event;
    w->on_close = video_on_close;
}

void app_open_video_path(const char *path) {
    app_open_video();
    wm_window_t *w = wm_find(VIDEO_TITLE);
    if (!w || !w->user || !path || !path[0]) return;
    video_state_t *st = (video_state_t *)w->user;
    if (video_load_file(st, path)) {
        st->playing = true;
        st->last_tick_ms = timer_get_ms();
    }
    wm_focus(w);
    wm_invalidate(w);
}

void media_player_tick(void) {
    music_tick();
    video_tick();
}
