#ifndef AUDIO_CODEC_H
#define AUDIO_CODEC_H

#include "../include/types.h"

/* Status codes */
#define CODEC_OK               0
#define CODEC_ERR_INVALID     -1
#define CODEC_ERR_UNSUPPORTED -2
#define CODEC_ERR_OOM         -3
#define CODEC_ERR_IO          -4
#define CODEC_ERR_OVERFLOW    -5

/* Media container / codec kinds */
enum {
    MEDIA_UNKNOWN = 0,
    MEDIA_AUDIO_WAV,
    MEDIA_AUDIO_PCM,
    MEDIA_AUDIO_MIDI,
    MEDIA_VIDEO_AVI,
    MEDIA_VIDEO_GIF,
    MEDIA_VIDEO_PPM,
    MEDIA_VIDEO_MYV,
    MEDIA_UNSUPPORTED
};

/* Hard safety caps for freestanding kernel heap */
#define CODEC_MAX_MIDI_EVENTS  1024u
#define CODEC_MAX_VIDEO_W      640u
#define CODEC_MAX_VIDEO_H      480u
#define CODEC_MAX_GIF_FRAMES   128u
#define CODEC_MAX_AVI_FRAMES   1024u
#define CODEC_MAX_MYV_FRAMES   1024u
#define CODEC_VIS_BARS         24

/* Result of probing raw file bytes + optional filename extension */
typedef struct {
    int  kind;              /* MEDIA_* */
    bool supported;
    char format_name[32];   /* e.g. "WAV PCM", "MP4 / H.264" */
    char detail[80];        /* human-readable summary or unsupported reason */
} media_probe_t;

/* Discrete tone event (used for MIDI / PC Speaker playback) */
typedef struct {
    uint32_t freq_hz;
    uint32_t start_ms;
    uint32_t dur_ms;
} tone_event_t;

/* Decoded audio track descriptor (pcm_data references caller buffer unless owns_pcm) */
typedef struct {
    int            kind;             /* MEDIA_AUDIO_* */
    uint32_t       sample_rate;      /* Hz */
    uint16_t       channels;         /* 1 = mono, 2 = stereo */
    uint16_t       bits_per_sample;  /* 8 (unsigned) or 16 (signed LE) */
    uint32_t       num_frames;       /* sample frames per channel */
    uint32_t       duration_ms;
    uint32_t       byte_rate;
    uint32_t       data_offset;
    uint32_t       data_bytes;
    const uint8_t *pcm_data;
    bool           owns_pcm;
    char           format_str[40];
    tone_event_t  *events;           /* MIDI tone events (heap-allocated) */
    uint32_t       event_count;
} audio_track_t;

/* Frame index entry (for AVI / MYV / PPM / GIF) */
typedef struct {
    uint32_t offset;       /* byte offset into src_data */
    uint32_t size;         /* byte length of chunk/frame */
    uint32_t start_ms;     /* cumulative timestamp */
    uint32_t delay_ms;     /* display duration */
    /* GIF-specific sub-frame metadata (unused for other formats) */
    uint16_t gx, gy, gw, gh;
    uint8_t  disposal;
    uint8_t  trans_idx;
    uint8_t  flags;        /* bit 0: has_trans, bit 1: interlaced, bit 2: has_lct */
    uint8_t  lct_bits;
    uint32_t lct_offset;
    uint16_t lct_entries;
} video_frame_idx_t;

/* AVI compression FourCC values */
#define CODEC_BI_RGB   0u
#define CODEC_BI_RLE8  1u

/* Decoded video / animation stream handle (heap-allocated internals) */
typedef struct {
    int                kind;            /* MEDIA_VIDEO_* */
    uint16_t           width;
    uint16_t           height;
    uint16_t           fps;             /* integer FPS, 0 if variable (GIF) */
    uint16_t           bpp;             /* source bits per pixel */
    uint32_t           compression;     /* CODEC_BI_RGB / CODEC_BI_RLE8 */
    uint32_t           frame_count;
    uint32_t           duration_ms;
    bool               bottom_up;       /* positive AVI height */
    bool               has_audio;
    uint32_t           audio_rate;
    uint16_t           audio_channels;
    uint16_t           audio_bits;
    uint32_t           loop_count;      /* 0 = infinite */
    char               codec_name[32];
    const uint8_t     *src_data;        /* caller-owned raw file buffer */
    uint32_t           src_size;
    video_frame_idx_t *frames;
    uint32_t           palette[256];    /* AVI 8bpp RGBQUAD or GIF GCT (ARGB32) */
    uint32_t           palette_count;
    uint8_t            gif_bg_idx;
    uint32_t          *cur_frame;       /* ARGB32 width*height output buffer */
    uint32_t          *prev_frame;      /* ARGB32 backup for GIF disposal=3 */
    int                cur_index;       /* currently decoded frame index, -1 none */
    /* First audio chunk metadata in AVI (for optional info/playback) */
    uint32_t           avi_audio_offset;
    uint32_t           avi_audio_bytes;
} video_stream_t;

/* ---- Container / codec probing ---- */
int  codec_probe(const uint8_t *data, uint32_t size, const char *filename,
                 media_probe_t *out);
bool codec_is_audio_filename(const char *name);
bool codec_is_video_filename(const char *name);

/* ---- Audio loaders & helpers (pure integer math) ---- */
int  codec_parse_wav(const uint8_t *data, uint32_t size, audio_track_t *out);
int  codec_load_raw_pcm(const uint8_t *data, uint32_t size,
                        uint32_t sample_rate, uint16_t channels, uint16_t bits,
                        audio_track_t *out);
int  codec_parse_midi(const uint8_t *data, uint32_t size, audio_track_t *out);
void codec_audio_free(audio_track_t *track);

/* Integer sample format conversion & resampling */
int16_t  codec_u8_to_s16(uint8_t s);
uint8_t  codec_s16_to_u8(int16_t s);
int16_t  codec_sample_s16_mono(const audio_track_t *t, uint32_t frame_idx);
uint32_t codec_convert_pcm_s16_stereo(const audio_track_t *t,
                                      uint32_t start_frame,
                                      uint32_t dst_rate,
                                      int16_t *dst_lr,
                                      uint32_t max_dst_frames);

/* Dominant frequency estimator for PC Speaker tone approximation fallback */
uint32_t codec_estimate_tone_hz(const audio_track_t *t,
                                uint32_t start_frame,
                                uint32_t window_frames);

/* Active tone frequency at playback timestamp (ms) for MIDI tracks */
uint32_t codec_midi_freq_at(const audio_track_t *t, uint32_t pos_ms);

/* Peak-energy waveform bars (0..100) for live visualizer */
void codec_extract_waveform_bars(const audio_track_t *t,
                                 uint32_t pos_ms,
                                 uint32_t window_ms,
                                 uint8_t bars[CODEC_VIS_BARS]);

/* ---- Video / animation decoders (pure integer math) ---- */
int  codec_video_open(const uint8_t *data, uint32_t size, const char *filename,
                      video_stream_t *out, char *err_buf, uint32_t err_cap);
int  codec_video_decode_frame(video_stream_t *vs, uint32_t frame_idx);
int  codec_video_frame_at_ms(const video_stream_t *vs, uint32_t pos_ms);
void codec_video_free(video_stream_t *vs);

#endif
