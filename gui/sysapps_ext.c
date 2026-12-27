#include "sysapps_ext.h"
#include "../lib/string.h"

int img_viewer_open(img_viewer_state_t *st, uint32_t w, uint32_t h) {
    if (!st || !w || !h) return -1;
    st->width = w;
    st->height = h;
    st->zoom_pct = 100;
    st->rot_deg = 0;
    return 0;
}

int pdf_parse_header(const uint8_t *data, size_t len, pdf_doc_info_t *out) {
    if (!data || !out || len < 8) return -1;
    if (memcmp(data, "%PDF-", 5) != 0) return -1;
    memset(out, 0, sizeof(*out));
    out->valid = 1;
    out->ver_major = (uint8_t)(data[5] - '0');
    out->ver_minor = (uint8_t)(data[7] - '0');
    /* Count "/Type /Page" occurrences (excluding "/Pages") */
    uint32_t pages = 0;
    for (size_t i = 0; i + 11 <= len; i++) {
        if (memcmp(data + i, "/Type /Page", 11) == 0) {
            if (i + 11 == len || data[i + 11] != 's') pages++;
        }
    }
    out->page_count = pages ? pages : 1;
    out->current_page = 1;
    return 0;
}

int media_player_load(media_player_state_t *mp, const char *name, media_codec_t codec, uint32_t dur_ms) {
    if (!mp || !name) return -1;
    memset(mp, 0, sizeof(*mp));
    strncpy(mp->track_name, name, sizeof(mp->track_name) - 1);
    mp->codec = codec;
    mp->duration_ms = dur_ms;
    mp->playing = 1;
    return 0;
}

int media_player_seek(media_player_state_t *mp, uint32_t pos_ms) {
    if (!mp) return -1;
    mp->pos_ms = pos_ms > mp->duration_ms ? mp->duration_ms : pos_ms;
    return 0;
}

int camera_app_start(camera_app_state_t *cam, uint16_t w, uint16_t h) {
    if (!cam || !w || !h) return -1;
    memset(cam, 0, sizeof(*cam));
    cam->active = 1;
    cam->width = w;
    cam->height = h;
    return 0;
}

int camera_app_snap(camera_app_state_t *cam) {
    if (!cam || !cam->active) return -1;
    cam->photos_taken++;
    return 0;
}

int arch_parse_tar(const uint8_t *tar, size_t len, arch_entry_t *out, int max_out) {
    if (!tar || !out || max_out <= 0) return -1;
    int cnt = 0;
    size_t off = 0;
    while (off + 512 <= len && cnt < max_out) {
        if (tar[off] == '\0') break;
        if (memcmp(tar + off + 257, "ustar", 5) != 0) break;
        strncpy(out[cnt].name, (const char *)(tar + off), 31);
        out[cnt].name[31] = '\0';
        uint32_t sz = 0;
        for (int i = 0; i < 11; i++) {
            uint8_t ch = tar[off + 124 + i];
            if (ch >= '0' && ch <= '7') sz = (sz << 3) | (uint32_t)(ch - '0');
        }
        out[cnt].size = sz;
        out[cnt].is_dir = (tar[off + 156] == '5') ? 1U : 0U;
        cnt++;
        size_t blocks = (sz + 511U) / 512U;
        off += (1U + blocks) * 512U;
    }
    return cnt;
}

int arch_parse_zip_lfh(const uint8_t *zip, size_t len, arch_entry_t *out) {
    if (!zip || !out || len < 30) return -1;
    /* PK\x03\x04 */
    if (zip[0] != 0x50 || zip[1] != 0x4B || zip[2] != 0x03 || zip[3] != 0x04) return -1;
    uint32_t uncomp = (uint32_t)zip[22] | ((uint32_t)zip[23] << 8) |
                      ((uint32_t)zip[24] << 16) | ((uint32_t)zip[25] << 24);
    uint16_t nlen = (uint16_t)zip[26] | ((uint16_t)zip[27] << 8);
    if (30U + nlen > len) return -1;
    size_t cp = nlen < 31 ? nlen : 31;
    memcpy(out->name, zip + 30, cp);
    out->name[cp] = '\0';
    out->size = uncomp;
    out->is_dir = 0;
    return 0;
}
