#ifndef SYSAPPS_EXT_H
#define SYSAPPS_EXT_H

#include "../include/types.h"

/* Image & Document (PDF) Viewers */
typedef struct img_viewer_state {
    uint32_t width;
    uint32_t height;
    uint16_t zoom_pct;
    uint16_t rot_deg;
} img_viewer_state_t;

typedef struct pdf_doc_info {
    uint8_t  valid;
    uint8_t  ver_major;
    uint8_t  ver_minor;
    uint32_t page_count;
    uint32_t current_page;
} pdf_doc_info_t;

int img_viewer_open(img_viewer_state_t *st, uint32_t w, uint32_t h);
int pdf_parse_header(const uint8_t *data, size_t len, pdf_doc_info_t *out);

/* Music & Video Player */
typedef enum {
    CODEC_PCM = 0,
    CODEC_MP3,
    CODEC_AAC,
    CODEC_H264,
    CODEC_VP9
} media_codec_t;

typedef struct media_player_state {
    uint8_t       playing;
    media_codec_t codec;
    uint32_t      duration_ms;
    uint32_t      pos_ms;
    char          track_name[32];
} media_player_state_t;

int media_player_load(media_player_state_t *mp, const char *name, media_codec_t codec, uint32_t dur_ms);
int media_player_seek(media_player_state_t *mp, uint32_t pos_ms);

/* Camera App */
typedef struct camera_app_state {
    uint8_t  active;
    uint32_t photos_taken;
    uint16_t width;
    uint16_t height;
} camera_app_state_t;

int camera_app_start(camera_app_state_t *cam, uint16_t w, uint16_t h);
int camera_app_snap(camera_app_state_t *cam);

/* Archive Manager (ZIP / TAR) */
#define ARCH_MAX_ENTRIES 16
typedef struct arch_entry {
    char     name[32];
    uint32_t size;
    uint8_t  is_dir;
} arch_entry_t;

int arch_parse_tar(const uint8_t *tar, size_t len, arch_entry_t *out, int max_out);
int arch_parse_zip_lfh(const uint8_t *zip, size_t len, arch_entry_t *out);

#endif
