#include "codec.h"
#include "../kernel/heap.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* ---- Little-endian / big-endian safe readers ---- */

static inline uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline int32_t rd_le32s(const uint8_t *p) {
    return (int32_t)rd_le32(p);
}

static inline int16_t rd_le16s(const uint8_t *p) {
    return (int16_t)rd_le16(p);
}

static inline uint16_t rd_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static inline bool fcc_eq(const uint8_t *p, const char *s) {
    return p[0] == (uint8_t)s[0] && p[1] == (uint8_t)s[1] &&
           p[2] == (uint8_t)s[2] && p[3] == (uint8_t)s[3];
}

static void str_copy(char *dst, uint32_t cap, const char *src) {
    if (!dst || cap == 0) return;
    uint32_t i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static bool has_ext_ci(const char *name, const char *ext) {
    if (!name || !ext) return false;
    size_t nl = strlen(name);
    size_t el = strlen(ext);
    if (nl < el) return false;
    const char *p = name + (nl - el);
    for (size_t i = 0; i < el; i++) {
        int a = tolower((int)(unsigned char)p[i]);
        int b = tolower((int)(unsigned char)ext[i]);
        if (a != b) return false;
    }
    return true;
}

static bool bytes_contain(const uint8_t *data, uint32_t size,
                          uint32_t limit, const char *pat) {
    if (!data || !pat) return false;
    uint32_t plen = (uint32_t)strlen(pat);
    if (plen == 0) return false;
    uint32_t scan = size < limit ? size : limit;
    if (scan < plen) return false;
    for (uint32_t i = 0; i <= scan - plen; i++) {
        if (memcmp(data + i, pat, plen) == 0) return true;
    }
    return false;
}

static bool avi_fcc_supported(uint32_t comp, char fcc_out[5]) {
    fcc_out[0] = (char)(comp & 0xFFu);
    fcc_out[1] = (char)((comp >> 8) & 0xFFu);
    fcc_out[2] = (char)((comp >> 16) & 0xFFu);
    fcc_out[3] = (char)((comp >> 24) & 0xFFu);
    fcc_out[4] = '\0';
    for (int i = 0; i < 4; i++) {
        if (fcc_out[i] < 32 || fcc_out[i] > 126) fcc_out[i] = '?';
    }
    if (comp == CODEC_BI_RGB || comp == CODEC_BI_RLE8) return true;
    if (memcmp(fcc_out, "DIB ", 4) == 0 || memcmp(fcc_out, "RGB ", 4) == 0) return true;
    if (memcmp(fcc_out, "RLE8", 4) == 0) return true;
    return false;
}

static const char *friendly_fourcc_name(uint32_t comp) {
    char f[5];
    avi_fcc_supported(comp, f);
    if (bytes_contain((const uint8_t *)f, 4, 4, "H264") ||
        bytes_contain((const uint8_t *)f, 4, 4, "h264") ||
        bytes_contain((const uint8_t *)f, 4, 4, "X264") ||
        bytes_contain((const uint8_t *)f, 4, 4, "x264") ||
        bytes_contain((const uint8_t *)f, 4, 4, "AVC1") ||
        bytes_contain((const uint8_t *)f, 4, 4, "avc1")) return "H.264 (AVC)";
    if (bytes_contain((const uint8_t *)f, 4, 4, "HEVC") ||
        bytes_contain((const uint8_t *)f, 4, 4, "H265") ||
        bytes_contain((const uint8_t *)f, 4, 4, "hvc1") ||
        bytes_contain((const uint8_t *)f, 4, 4, "hev1")) return "HEVC (H.265)";
    if (bytes_contain((const uint8_t *)f, 4, 4, "AV01") ||
        bytes_contain((const uint8_t *)f, 4, 4, "av01")) return "AV1";
    if (bytes_contain((const uint8_t *)f, 4, 4, "VP90") ||
        bytes_contain((const uint8_t *)f, 4, 4, "vp09")) return "VP9";
    if (bytes_contain((const uint8_t *)f, 4, 4, "VP80") ||
        bytes_contain((const uint8_t *)f, 4, 4, "vp08")) return "VP8";
    if (bytes_contain((const uint8_t *)f, 4, 4, "MJPG") ||
        bytes_contain((const uint8_t *)f, 4, 4, "mjpg")) return "Motion JPEG";
    if (bytes_contain((const uint8_t *)f, 4, 4, "XVID") ||
        bytes_contain((const uint8_t *)f, 4, 4, "xvid") ||
        bytes_contain((const uint8_t *)f, 4, 4, "DIVX") ||
        bytes_contain((const uint8_t *)f, 4, 4, "DX50") ||
        bytes_contain((const uint8_t *)f, 4, 4, "FMP4")) return "MPEG-4 Part 2";
    return NULL;
}

bool codec_is_audio_filename(const char *name) {
    if (!name) return false;
    return has_ext_ci(name, ".wav") || has_ext_ci(name, ".pcm") ||
           has_ext_ci(name, ".raw") || has_ext_ci(name, ".mid") ||
           has_ext_ci(name, ".midi") || has_ext_ci(name, ".mp3") ||
           has_ext_ci(name, ".flac") || has_ext_ci(name, ".ogg") ||
           has_ext_ci(name, ".opus") || has_ext_ci(name, ".aac") ||
           has_ext_ci(name, ".m4a") || has_ext_ci(name, ".wma");
}

bool codec_is_video_filename(const char *name) {
    if (!name) return false;
    return has_ext_ci(name, ".avi") || has_ext_ci(name, ".gif") ||
           has_ext_ci(name, ".ppm") || has_ext_ci(name, ".myv") ||
           has_ext_ci(name, ".mp4") || has_ext_ci(name, ".m4v") ||
           has_ext_ci(name, ".mov") || has_ext_ci(name, ".mkv") ||
           has_ext_ci(name, ".webm") || has_ext_ci(name, ".h264") ||
           has_ext_ci(name, ".264") || has_ext_ci(name, ".hevc") ||
           has_ext_ci(name, ".265") || has_ext_ci(name, ".h265") ||
           has_ext_ci(name, ".av1") || has_ext_ci(name, ".vp9") ||
           has_ext_ci(name, ".flv") || has_ext_ci(name, ".wmv") ||
           has_ext_ci(name, ".ts") || has_ext_ci(name, ".mpg") ||
           has_ext_ci(name, ".mpeg");
}

/* ---- Container / codec probe ---- */

static void set_unsupported(media_probe_t *out, const char *fmt, const char *detail) {
    out->kind = MEDIA_UNSUPPORTED;
    out->supported = false;
    str_copy(out->format_name, sizeof(out->format_name), fmt);
    str_copy(out->detail, sizeof(out->detail), detail);
}

int codec_probe(const uint8_t *data, uint32_t size, const char *filename,
                media_probe_t *out) {
    if (!out) return CODEC_ERR_INVALID;
    memset(out, 0, sizeof(*out));
    out->kind = MEDIA_UNKNOWN;
    out->supported = false;
    str_copy(out->format_name, sizeof(out->format_name), "Unknown");
    str_copy(out->detail, sizeof(out->detail), "Unrecognized media format");

    if (data && size >= 12) {
        /* RIFF containers: WAV and AVI */
        if (fcc_eq(data, "RIFF") && fcc_eq(data + 8, "WAVE")) {
            out->kind = MEDIA_AUDIO_WAV;
            out->supported = true;
            str_copy(out->format_name, sizeof(out->format_name), "WAV PCM");
            str_copy(out->detail, sizeof(out->detail), "RIFF/WAVE audio");
            return CODEC_OK;
        }
        if (fcc_eq(data, "RIFF") && fcc_eq(data + 8, "AVI ")) {
            /* Peek hdrl/strf for compression FourCC to report unsupported codecs honestly */
            uint32_t scan = size < 4096u ? size : 4096u;
            for (uint32_t p = 12; p + 8 <= scan; ) {
                uint32_t csize = rd_le32(data + p + 4);
                if (fcc_eq(data + p, "LIST") && p + 12 <= scan) {
                    if (fcc_eq(data + p + 8, "hdrl") || fcc_eq(data + p + 8, "strl")) {
                        p += 12;
                        continue;
                    }
                }
                if (fcc_eq(data + p, "strf") && p + 8 + 20 <= scan && csize >= 40) {
                    uint32_t comp = rd_le32(data + p + 8 + 16);
                    char fcc[5];
                    if (avi_fcc_supported(comp, fcc)) {
                        out->kind = MEDIA_VIDEO_AVI;
                        out->supported = true;
                        snprintf(out->format_name, sizeof(out->format_name),
                                 comp == CODEC_BI_RLE8 ? "AVI (BI_RLE8)" : "AVI (BI_RGB)");
                        str_copy(out->detail, sizeof(out->detail), "Uncompressed / RLE8 AVI video");
                    } else {
                        const char *name = friendly_fourcc_name(comp);
                        char fmt[32];
                        char det[80];
                        if (name) {
                            snprintf(fmt, sizeof(fmt), "AVI / %s", name);
                            snprintf(det, sizeof(det), "Unsupported codec: %s in AVI", name);
                        } else {
                            snprintf(fmt, sizeof(fmt), "AVI / %s", fcc);
                            snprintf(det, sizeof(det), "Unsupported codec: '%s' in AVI", fcc);
                        }
                        set_unsupported(out, fmt, det);
                    }
                    return CODEC_OK;
                }
                uint32_t step = 8u + csize + (csize & 1u);
                if (step < 8u || p + step <= p) break;
                p += step;
            }
            out->kind = MEDIA_VIDEO_AVI;
            out->supported = true;
            str_copy(out->format_name, sizeof(out->format_name), "AVI");
            str_copy(out->detail, sizeof(out->detail), "RIFF/AVI video container");
            return CODEC_OK;
        }

        /* ISO Base Media (MP4 / M4V / M4A / MOV) */
        if (fcc_eq(data + 4, "ftyp")) {
            const char *vcodec = NULL;
            if (bytes_contain(data, size, 4096u, "avc1") ||
                bytes_contain(data, size, 4096u, "avcC")) vcodec = "H.264 (AVC)";
            else if (bytes_contain(data, size, 4096u, "hvc1") ||
                     bytes_contain(data, size, 4096u, "hev1") ||
                     bytes_contain(data, size, 4096u, "hvcC")) vcodec = "HEVC (H.265)";
            else if (bytes_contain(data, size, 4096u, "av01") ||
                     bytes_contain(data, size, 4096u, "av1C")) vcodec = "AV1";
            else if (bytes_contain(data, size, 4096u, "vp09")) vcodec = "VP9";
            else if (fcc_eq(data + 8, "M4A ")) vcodec = "AAC Audio";
            else if (fcc_eq(data + 8, "qt  ")) vcodec = "QuickTime MOV";

            char fmt[32];
            char det[80];
            if (vcodec) {
                snprintf(fmt, sizeof(fmt), "MP4 / %s", vcodec);
                snprintf(det, sizeof(det), "Unsupported codec: %s in MP4 container", vcodec);
            } else {
                str_copy(fmt, sizeof(fmt), "MP4");
                str_copy(det, sizeof(det), "Unsupported codec: MP4/ISO-BMFF container");
            }
            set_unsupported(out, fmt, det);
            return CODEC_OK;
        }
    }

    if (data && size >= 6) {
        if (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0) {
            out->kind = MEDIA_VIDEO_GIF;
            out->supported = true;
            str_copy(out->format_name, sizeof(out->format_name), "GIF");
            str_copy(out->detail, sizeof(out->detail), "Animated GIF (LZW)");
            return CODEC_OK;
        }
    }

    if (data && size >= 4) {
        if (fcc_eq(data, "MThd")) {
            out->kind = MEDIA_AUDIO_MIDI;
            out->supported = true;
            str_copy(out->format_name, sizeof(out->format_name), "MIDI");
            str_copy(out->detail, sizeof(out->detail), "Standard MIDI sequence");
            return CODEC_OK;
        }
        if (fcc_eq(data, "MYV1")) {
            out->kind = MEDIA_VIDEO_MYV;
            out->supported = true;
            str_copy(out->format_name, sizeof(out->format_name), "MYV1");
            str_copy(out->detail, sizeof(out->detail), "Raw MyOS RGB frame sequence");
            return CODEC_OK;
        }
        /* Matroska / WebM (EBML magic) */
        if (data[0] == 0x1Au && data[1] == 0x45u && data[2] == 0xDFu && data[3] == 0xA3u) {
            bool is_webm = bytes_contain(data, size, 128u, "webm");
            const char *container = is_webm ? "WebM" : "MKV";
            const char *vc = NULL;
            if (bytes_contain(data, size, 4096u, "V_MPEG4/ISO/AVC")) vc = "H.264 (AVC)";
            else if (bytes_contain(data, size, 4096u, "V_MPEGH/ISO/HEVC")) vc = "HEVC (H.265)";
            else if (bytes_contain(data, size, 4096u, "V_VP9")) vc = "VP9";
            else if (bytes_contain(data, size, 4096u, "V_AV1")) vc = "AV1";
            else if (bytes_contain(data, size, 4096u, "V_VP8")) vc = "VP8";
            char fmt[32];
            char det[80];
            if (vc) {
                snprintf(fmt, sizeof(fmt), "%s / %s", container, vc);
                snprintf(det, sizeof(det), "Unsupported codec: %s in %s container", vc, container);
            } else {
                str_copy(fmt, sizeof(fmt), container);
                snprintf(det, sizeof(det), "Unsupported codec: %s container", container);
            }
            set_unsupported(out, fmt, det);
            return CODEC_OK;
        }
        if (fcc_eq(data, "OggS")) {
            if (bytes_contain(data, size, 256u, "OpusHead"))
                set_unsupported(out, "OGG / Opus", "Unsupported codec: Opus audio");
            else if (bytes_contain(data, size, 256u, "vorbis"))
                set_unsupported(out, "OGG / Vorbis", "Unsupported codec: Vorbis audio");
            else if (bytes_contain(data, size, 256u, "theora"))
                set_unsupported(out, "OGG / Theora", "Unsupported codec: Theora video");
            else
                set_unsupported(out, "OGG", "Unsupported codec: Ogg container");
            return CODEC_OK;
        }
        if (fcc_eq(data, "fLaC")) {
            set_unsupported(out, "FLAC", "Unsupported codec: FLAC lossless audio");
            return CODEC_OK;
        }
        if (data[0] == 0x30u && data[1] == 0x26u && data[2] == 0xB2u && data[3] == 0x75u) {
            set_unsupported(out, "WMV / ASF", "Unsupported codec: Windows Media (ASF/WMV)");
            return CODEC_OK;
        }
        if (data[0] == 'F' && data[1] == 'L' && data[2] == 'V' && data[3] == 0x01u) {
            set_unsupported(out, "FLV", "Unsupported codec: Flash Video (FLV)");
            return CODEC_OK;
        }
        if (data[0] == 0x00u && data[1] == 0x00u && data[2] == 0x01u && data[3] == 0xBAu) {
            set_unsupported(out, "MPEG-PS", "Unsupported codec: MPEG Program Stream");
            return CODEC_OK;
        }
        if ((data[0] == 0x00u && data[1] == 0x00u && data[2] == 0x00u && data[3] == 0x01u) ||
            (data[0] == 0x00u && data[1] == 0x00u && data[2] == 0x01u &&
             ((data[3] & 0x1Fu) == 7u || (data[3] & 0x1Fu) == 5u))) {
            set_unsupported(out, "H.264 / HEVC", "Unsupported codec: raw H.264/HEVC Annex-B bitstream");
            return CODEC_OK;
        }
    }

    if (data && size >= 3) {
        if (data[0] == 'I' && data[1] == 'D' && data[2] == '3') {
            set_unsupported(out, "MP3", "Unsupported codec: MP3 (MPEG Layer III)");
            return CODEC_OK;
        }
        if (data[0] == 'P' && data[1] == '6' &&
            (data[2] == ' ' || data[2] == '\n' || data[2] == '\r' || data[2] == '\t')) {
            out->kind = MEDIA_VIDEO_PPM;
            out->supported = true;
            str_copy(out->format_name, sizeof(out->format_name), "PPM (P6)");
            str_copy(out->detail, sizeof(out->detail), "Binary RGB image / frame");
            return CODEC_OK;
        }
        if (data[0] == 0xFFu && (data[1] & 0xE0u) == 0xE0u &&
            filename && has_ext_ci(filename, ".mp3")) {
            set_unsupported(out, "MP3", "Unsupported codec: MP3 (MPEG Layer III)");
            return CODEC_OK;
        }
    }

    /* Filename extension fallback */
    if (filename) {
        if (has_ext_ci(filename, ".pcm") || has_ext_ci(filename, ".raw")) {
            out->kind = MEDIA_AUDIO_PCM;
            out->supported = true;
            str_copy(out->format_name, sizeof(out->format_name), "RAW PCM");
            str_copy(out->detail, sizeof(out->detail), "Raw uncompressed PCM audio");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".mp4") || has_ext_ci(filename, ".m4v")) {
            set_unsupported(out, "MP4 / H.264", "Unsupported codec: MP4 (H.264/HEVC/AV1)");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".mov")) {
            set_unsupported(out, "QuickTime MOV", "Unsupported codec: QuickTime MOV");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".mkv")) {
            set_unsupported(out, "MKV", "Unsupported codec: Matroska (MKV)");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".webm")) {
            set_unsupported(out, "WebM / VP9", "Unsupported codec: WebM (VP8/VP9/AV1)");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".h264") || has_ext_ci(filename, ".264")) {
            set_unsupported(out, "H.264 (AVC)", "Unsupported codec: H.264 (AVC)");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".hevc") || has_ext_ci(filename, ".h265") ||
            has_ext_ci(filename, ".265")) {
            set_unsupported(out, "HEVC (H.265)", "Unsupported codec: HEVC (H.265)");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".av1")) {
            set_unsupported(out, "AV1", "Unsupported codec: AV1 video");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".vp9") || has_ext_ci(filename, ".vp8")) {
            set_unsupported(out, "VP8 / VP9", "Unsupported codec: VP8/VP9 video");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".flv")) {
            set_unsupported(out, "FLV", "Unsupported codec: Flash Video (FLV)");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".wmv") || has_ext_ci(filename, ".wma")) {
            set_unsupported(out, "WMV / WMA", "Unsupported codec: Windows Media");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".ts") || has_ext_ci(filename, ".mpg") ||
            has_ext_ci(filename, ".mpeg")) {
            set_unsupported(out, "MPEG", "Unsupported codec: MPEG video stream");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".mp3")) {
            set_unsupported(out, "MP3", "Unsupported codec: MP3 (MPEG Layer III)");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".flac")) {
            set_unsupported(out, "FLAC", "Unsupported codec: FLAC lossless audio");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".ogg")) {
            set_unsupported(out, "OGG", "Unsupported codec: Ogg Vorbis/Opus");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".opus")) {
            set_unsupported(out, "Opus", "Unsupported codec: Opus audio");
            return CODEC_OK;
        }
        if (has_ext_ci(filename, ".aac") || has_ext_ci(filename, ".m4a")) {
            set_unsupported(out, "AAC", "Unsupported codec: AAC audio");
            return CODEC_OK;
        }
    }

    return CODEC_ERR_UNSUPPORTED;
}

/* ---- Audio loaders ---- */

void codec_audio_free(audio_track_t *track) {
    if (!track) return;
    if (track->owns_pcm && track->pcm_data) {
        kfree((void *)(uintptr_t)track->pcm_data);
    }
    if (track->events) {
        kfree(track->events);
    }
    memset(track, 0, sizeof(*track));
}

int codec_parse_wav(const uint8_t *data, uint32_t size, audio_track_t *out) {
    if (!data || !out || size < 12) return CODEC_ERR_INVALID;
    memset(out, 0, sizeof(*out));
    if (!fcc_eq(data, "RIFF") || !fcc_eq(data + 8, "WAVE")) {
        return CODEC_ERR_INVALID;
    }

    bool got_fmt = false;
    bool got_data = false;
    uint16_t audio_fmt = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint16_t bits = 0;
    uint32_t data_off = 0;
    uint32_t data_len = 0;

    uint32_t pos = 12;
    while (pos + 8 <= size) {
        const uint8_t *ch = data + pos;
        uint32_t csize = rd_le32(ch + 4);
        uint32_t body = pos + 8;
        if (body > size) break;
        if (csize > size - body) {
            /* Clamp truncated data chunk to available bytes */
            if (fcc_eq(ch, "data")) csize = size - body;
            else break;
        }

        if (fcc_eq(ch, "fmt ") && csize >= 16) {
            audio_fmt   = rd_le16(data + body);
            channels    = rd_le16(data + body + 2);
            sample_rate = rd_le32(data + body + 4);
            bits        = rd_le16(data + body + 14);
            got_fmt = true;
        } else if (fcc_eq(ch, "data")) {
            data_off = body;
            data_len = csize;
            got_data = true;
        }

        uint32_t pad = csize & 1u;
        uint32_t next = body + csize + pad;
        if (next <= pos) break;
        pos = next;
    }

    if (!got_fmt || !got_data) return CODEC_ERR_INVALID;

    if (audio_fmt != 1u) {
        snprintf(out->format_str, sizeof(out->format_str),
                 "Unsupported WAV fmt=%u", (unsigned)audio_fmt);
        return CODEC_ERR_UNSUPPORTED;
    }
    if (channels < 1u || channels > 2u || (bits != 8u && bits != 16u) ||
        sample_rate < 1000u || sample_rate > 192000u) {
        snprintf(out->format_str, sizeof(out->format_str),
                 "Unsupported %uHz %ub %uch",
                 (unsigned)sample_rate, (unsigned)bits, (unsigned)channels);
        return CODEC_ERR_UNSUPPORTED;
    }

    uint32_t frame_bytes = (uint32_t)channels * ((uint32_t)bits / 8u);
    if (frame_bytes == 0) return CODEC_ERR_INVALID;

    uint32_t num_frames = data_len / frame_bytes;
    uint64_t dur_ms = sample_rate ? (((uint64_t)num_frames * 1000ULL) / (uint64_t)sample_rate) : 0ULL;

    out->kind = MEDIA_AUDIO_WAV;
    out->sample_rate = sample_rate;
    out->channels = channels;
    out->bits_per_sample = bits;
    out->num_frames = num_frames;
    out->duration_ms = dur_ms > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)dur_ms;
    out->byte_rate = sample_rate * frame_bytes;
    out->data_offset = data_off;
    out->data_bytes = num_frames * frame_bytes;
    out->pcm_data = data + data_off;
    out->owns_pcm = false;
    snprintf(out->format_str, sizeof(out->format_str), "WAV PCM");
    return CODEC_OK;
}

int codec_load_raw_pcm(const uint8_t *data, uint32_t size,
                       uint32_t sample_rate, uint16_t channels, uint16_t bits,
                       audio_track_t *out) {
    if (!data || !out || size == 0) return CODEC_ERR_INVALID;
    memset(out, 0, sizeof(*out));
    if (sample_rate == 0) sample_rate = 22050u;
    if (channels == 0) channels = 1u;
    if (bits == 0) bits = 16u;
    if (channels > 2u || (bits != 8u && bits != 16u) ||
        sample_rate < 1000u || sample_rate > 192000u) {
        return CODEC_ERR_UNSUPPORTED;
    }

    uint32_t frame_bytes = (uint32_t)channels * ((uint32_t)bits / 8u);
    if (frame_bytes == 0) return CODEC_ERR_INVALID;
    uint32_t num_frames = size / frame_bytes;
    uint64_t dur_ms = ((uint64_t)num_frames * 1000ULL) / (uint64_t)sample_rate;

    out->kind = MEDIA_AUDIO_PCM;
    out->sample_rate = sample_rate;
    out->channels = channels;
    out->bits_per_sample = bits;
    out->num_frames = num_frames;
    out->duration_ms = dur_ms > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)dur_ms;
    out->byte_rate = sample_rate * frame_bytes;
    out->data_offset = 0;
    out->data_bytes = num_frames * frame_bytes;
    out->pcm_data = data;
    out->owns_pcm = false;
    str_copy(out->format_str, sizeof(out->format_str), "RAW PCM");
    return CODEC_OK;
}

/* ---- Minimal SMF MIDI parser (integer note->Hz lookup table) ---- */

/* Nearest integer Hz for MIDI notes 0..127 (A4 = note 69 = 440 Hz) */
static const uint16_t g_midi_hz[128] = {
       8,    9,    9,   10,   10,   11,   12,   12,   13,   14,   15,   15,
      16,   17,   18,   19,   21,   22,   23,   24,   26,   28,   29,   31,
      33,   35,   37,   39,   41,   44,   46,   49,   52,   55,   58,   62,
      65,   69,   73,   78,   82,   87,   92,   98,  104,  110,  117,  123,
     131,  139,  147,  156,  165,  175,  185,  196,  208,  220,  233,  247,
     262,  277,  294,  311,  330,  349,  370,  392,  415,  440,  466,  494,
     523,  554,  587,  622,  659,  698,  740,  784,  831,  880,  932,  988,
    1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760, 1865, 1976,
    2093, 2217, 2349, 2489, 2637, 2794, 2960, 3136, 3322, 3520, 3729, 3951,
    4186, 4435, 4699, 4978, 5274, 5588, 5920, 6272, 6645, 7040, 7459, 7902,
    8372, 8870, 9397, 9956,10548,11175,11840,12544
};

static uint32_t midi_read_vlq(const uint8_t *data, uint32_t end, uint32_t *pos) {
    uint32_t val = 0;
    for (int i = 0; i < 4 && *pos < end; i++) {
        uint8_t b = data[(*pos)++];
        val = (val << 7) | (uint32_t)(b & 0x7Fu);
        if ((b & 0x80u) == 0) break;
    }
    return val;
}

typedef struct {
    bool     active;
    uint8_t  note;
    uint8_t  chan;
    uint32_t start_ms;
} midi_voice_t;

int codec_parse_midi(const uint8_t *data, uint32_t size, audio_track_t *out) {
    if (!data || !out || size < 14) return CODEC_ERR_INVALID;
    memset(out, 0, sizeof(*out));
    if (!fcc_eq(data, "MThd")) return CODEC_ERR_INVALID;

    uint32_t hdr_len = rd_be32(data + 4);
    if (hdr_len < 6 || 8u + hdr_len > size) return CODEC_ERR_INVALID;
    uint16_t ntracks = rd_be16(data + 10);
    uint16_t div_raw = rd_be16(data + 12);
    uint32_t tpqn = (div_raw & 0x8000u) ? 120u : (uint32_t)div_raw;
    if (tpqn == 0) tpqn = 480u;

    tone_event_t *evs = (tone_event_t *)kmalloc(sizeof(tone_event_t) * CODEC_MAX_MIDI_EVENTS);
    if (!evs) return CODEC_ERR_OOM;
    uint32_t ev_count = 0;

    uint32_t us_per_qn = 500000u; /* 120 BPM default */
    uint32_t pos = 8u + hdr_len;
    uint32_t max_end_ms = 0;

    for (uint16_t tr = 0; tr < ntracks && pos + 8 <= size; tr++) {
        if (!fcc_eq(data + pos, "MTrk")) break;
        uint32_t tlen = rd_be32(data + pos + 4);
        uint32_t tstart = pos + 8u;
        uint32_t tend = (tlen > size - tstart) ? size : (tstart + tlen);
        uint32_t p = tstart;
        uint8_t running = 0;
        uint64_t cur_us = 0;
        midi_voice_t voices[16];
        memset(voices, 0, sizeof(voices));

        while (p < tend) {
            uint32_t delta = midi_read_vlq(data, tend, &p);
            if (p >= tend) break;
            cur_us += ((uint64_t)delta * (uint64_t)us_per_qn) / (uint64_t)tpqn;
            uint32_t cur_ms = (uint32_t)(cur_us / 1000ULL);

            uint8_t status = data[p];
            if (status & 0x80u) {
                p++;
                if (status < 0xF0u) running = status;
            } else {
                status = running;
            }
            if (status == 0) break;

            if (status == 0xFFu) {
                if (p >= tend) break;
                uint8_t meta_type = data[p++];
                uint32_t mlen = midi_read_vlq(data, tend, &p);
                if (mlen > tend - p) break;
                if (meta_type == 0x51u && mlen == 3u) {
                    us_per_qn = ((uint32_t)data[p] << 16) |
                                ((uint32_t)data[p + 1] << 8) |
                                (uint32_t)data[p + 2];
                    if (us_per_qn < 1000u) us_per_qn = 500000u;
                } else if (meta_type == 0x2Fu) {
                    p += mlen;
                    break;
                }
                p += mlen;
                continue;
            }
            if (status == 0xF0u || status == 0xF7u) {
                uint32_t slen = midi_read_vlq(data, tend, &p);
                if (slen > tend - p) break;
                p += slen;
                continue;
            }

            uint8_t kind = status & 0xF0u;
            uint8_t chan = status & 0x0Fu;
            if (kind == 0xC0u || kind == 0xD0u) {
                if (p < tend) p++;
                continue;
            }
            if (p + 2 > tend) break;
            uint8_t d1 = data[p++];
            uint8_t d2 = data[p++];

            if (kind == 0x90u && d2 > 0) {
                /* Note-On */
                int slot = -1;
                for (int i = 0; i < 16; i++) {
                    if (!voices[i].active) { slot = i; break; }
                }
                if (slot < 0) slot = 0;
                voices[slot].active = true;
                voices[slot].note = d1 & 0x7Fu;
                voices[slot].chan = chan;
                voices[slot].start_ms = cur_ms;
            } else if (kind == 0x80u || (kind == 0x90u && d2 == 0)) {
                /* Note-Off */
                uint8_t note = d1 & 0x7Fu;
                for (int i = 0; i < 16; i++) {
                    if (voices[i].active && voices[i].note == note && voices[i].chan == chan) {
                        uint32_t dur = cur_ms > voices[i].start_ms ? (cur_ms - voices[i].start_ms) : 20u;
                        if (dur > 10000u) dur = 10000u;
                        if (ev_count < CODEC_MAX_MIDI_EVENTS) {
                            evs[ev_count].freq_hz = g_midi_hz[note];
                            evs[ev_count].start_ms = voices[i].start_ms;
                            evs[ev_count].dur_ms = dur;
                            ev_count++;
                        }
                        if (voices[i].start_ms + dur > max_end_ms) {
                            max_end_ms = voices[i].start_ms + dur;
                        }
                        voices[i].active = false;
                        break;
                    }
                }
            }
        }

        /* Flush any lingering notes at track end */
        uint32_t end_ms = (uint32_t)(cur_us / 1000ULL);
        for (int i = 0; i < 16; i++) {
            if (voices[i].active && ev_count < CODEC_MAX_MIDI_EVENTS) {
                uint32_t dur = end_ms > voices[i].start_ms ? (end_ms - voices[i].start_ms) : 120u;
                if (dur > 4000u) dur = 4000u;
                evs[ev_count].freq_hz = g_midi_hz[voices[i].note & 0x7Fu];
                evs[ev_count].start_ms = voices[i].start_ms;
                evs[ev_count].dur_ms = dur;
                ev_count++;
                if (voices[i].start_ms + dur > max_end_ms) {
                    max_end_ms = voices[i].start_ms + dur;
                }
            }
        }

        pos = tend;
    }

    if (ev_count == 0) {
        kfree(evs);
        return CODEC_ERR_INVALID;
    }

    /* Simple insertion sort by start_ms (max 1024 entries, fast on near-sorted MIDI) */
    for (uint32_t i = 1; i < ev_count; i++) {
        tone_event_t key = evs[i];
        uint32_t j = i;
        while (j > 0 && evs[j - 1].start_ms > key.start_ms) {
            evs[j] = evs[j - 1];
            j--;
        }
        evs[j] = key;
    }

    out->kind = MEDIA_AUDIO_MIDI;
    out->sample_rate = 0;
    out->channels = 1;
    out->bits_per_sample = 0;
    out->duration_ms = max_end_ms;
    out->events = evs;
    out->event_count = ev_count;
    snprintf(out->format_str, sizeof(out->format_str), "MIDI (%u notes)", (unsigned)ev_count);
    return CODEC_OK;
}

/* ---- Integer sample conversion & resampling ---- */

int16_t codec_u8_to_s16(uint8_t s) {
    return (int16_t)(((int32_t)s - 128) * 256);
}

uint8_t codec_s16_to_u8(int16_t s) {
    int32_t v = ((int32_t)s / 256) + 128;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

static void read_frame_lr(const audio_track_t *t, uint32_t frame_idx,
                          int16_t *l_out, int16_t *r_out) {
    if (!t || !t->pcm_data || frame_idx >= t->num_frames) {
        *l_out = 0;
        *r_out = 0;
        return;
    }
    if (t->bits_per_sample == 8u) {
        uint32_t off = frame_idx * (uint32_t)t->channels;
        int16_t l = codec_u8_to_s16(t->pcm_data[off]);
        int16_t r = (t->channels == 2u) ? codec_u8_to_s16(t->pcm_data[off + 1u]) : l;
        *l_out = l;
        *r_out = r;
    } else {
        uint32_t off = frame_idx * (uint32_t)t->channels * 2u;
        int16_t l = rd_le16s(t->pcm_data + off);
        int16_t r = (t->channels == 2u) ? rd_le16s(t->pcm_data + off + 2u) : l;
        *l_out = l;
        *r_out = r;
    }
}

int16_t codec_sample_s16_mono(const audio_track_t *t, uint32_t frame_idx) {
    int16_t l = 0, r = 0;
    read_frame_lr(t, frame_idx, &l, &r);
    return (int16_t)(((int32_t)l + (int32_t)r) / 2);
}

uint32_t codec_convert_pcm_s16_stereo(const audio_track_t *t,
                                      uint32_t start_frame,
                                      uint32_t dst_rate,
                                      int16_t *dst_lr,
                                      uint32_t max_dst_frames) {
    if (!t || !t->pcm_data || !dst_lr || max_dst_frames == 0 ||
        t->sample_rate == 0 || dst_rate == 0 || start_frame >= t->num_frames) {
        return 0;
    }

    uint32_t out_n = 0;
    uint32_t src_rate = t->sample_rate;
    /* 16.16 fixed-point step using 64-bit integer arithmetic */
    uint64_t step_fp = ((uint64_t)src_rate << 16) / (uint64_t)dst_rate;
    if (step_fp == 0) step_fp = 1;
    uint64_t pos_fp = (uint64_t)start_frame << 16;

    while (out_n < max_dst_frames) {
        uint32_t idx0 = (uint32_t)(pos_fp >> 16);
        if (idx0 >= t->num_frames) break;
        uint32_t frac = (uint32_t)(pos_fp & 0xFFFFu);
        uint32_t idx1 = (idx0 + 1u < t->num_frames) ? (idx0 + 1u) : idx0;

        int16_t l0 = 0, r0 = 0, l1 = 0, r1 = 0;
        read_frame_lr(t, idx0, &l0, &r0);
        read_frame_lr(t, idx1, &l1, &r1);

        int32_t l = (int32_t)l0 + (((int32_t)l1 - (int32_t)l0) * (int32_t)frac) / 65536;
        int32_t r = (int32_t)r0 + (((int32_t)r1 - (int32_t)r0) * (int32_t)frac) / 65536;
        dst_lr[out_n * 2u] = (int16_t)l;
        dst_lr[out_n * 2u + 1u] = (int16_t)r;
        out_n++;
        pos_fp += step_fp;
    }
    return out_n;
}

uint32_t codec_estimate_tone_hz(const audio_track_t *t,
                                uint32_t start_frame,
                                uint32_t window_frames) {
    if (!t || !t->pcm_data || t->sample_rate == 0 || window_frames < 8u ||
        start_frame >= t->num_frames) {
        return 0;
    }
    uint32_t avail = t->num_frames - start_frame;
    if (window_frames > avail) window_frames = avail;

    uint32_t zc = 0;
    int32_t peak = 0;
    int16_t prev = codec_sample_s16_mono(t, start_frame);
    int32_t ap = prev < 0 ? -prev : prev;
    if (ap > peak) peak = ap;

    for (uint32_t i = 1; i < window_frames; i++) {
        int16_t s = codec_sample_s16_mono(t, start_frame + i);
        int32_t a = s < 0 ? -s : s;
        if (a > peak) peak = a;
        if ((prev < 0 && s >= 0) || (prev >= 0 && s < 0)) zc++;
        prev = s;
    }
    /* Ignore near-silence */
    if (peak < 800 || zc < 2u) return 0;

    uint64_t hz = ((uint64_t)zc * (uint64_t)t->sample_rate) / (2ULL * (uint64_t)window_frames);
    if (hz < 40ULL) hz = 40ULL;
    if (hz > 4000ULL) hz = 4000ULL;
    return (uint32_t)hz;
}

uint32_t codec_midi_freq_at(const audio_track_t *t, uint32_t pos_ms) {
    if (!t || !t->events || t->event_count == 0) return 0;
    uint32_t best = 0;
    for (uint32_t i = 0; i < t->event_count; i++) {
        const tone_event_t *e = &t->events[i];
        if (e->start_ms > pos_ms) break;
        if (pos_ms < e->start_ms + e->dur_ms) {
            if (e->freq_hz >= 20u && e->freq_hz <= 20000u) {
                best = e->freq_hz; /* prefer latest active voice */
            }
        }
    }
    return best;
}

void codec_extract_waveform_bars(const audio_track_t *t,
                                 uint32_t pos_ms,
                                 uint32_t window_ms,
                                 uint8_t bars[CODEC_VIS_BARS]) {
    for (int i = 0; i < CODEC_VIS_BARS; i++) bars[i] = 0;
    if (!t || window_ms == 0) return;

    if (t->kind == MEDIA_AUDIO_MIDI && t->events && t->event_count > 0) {
        for (uint32_t i = 0; i < t->event_count; i++) {
            const tone_event_t *e = &t->events[i];
            if (e->start_ms > pos_ms + window_ms) break;
            if (e->start_ms + e->dur_ms > pos_ms && e->freq_hz > 0) {
                /* Map log-like frequency range 60..2400 Hz into 0..23 */
                uint32_t f = e->freq_hz;
                int idx = 0;
                if (f <= 80u) idx = 0;
                else if (f >= 2400u) idx = CODEC_VIS_BARS - 1;
                else idx = (int)(((f - 80u) * (CODEC_VIS_BARS - 1u)) / 2320u);
                if (idx >= 0 && idx < CODEC_VIS_BARS) {
                    if (bars[idx] < 92) bars[idx] = 92;
                    if (idx > 0 && bars[idx - 1] < 54) bars[idx - 1] = 54;
                    if (idx + 1 < CODEC_VIS_BARS && bars[idx + 1] < 54) bars[idx + 1] = 54;
                    if (idx > 1 && bars[idx - 2] < 28) bars[idx - 2] = 28;
                    if (idx + 2 < CODEC_VIS_BARS && bars[idx + 2] < 28) bars[idx + 2] = 28;
                }
            }
        }
        return;
    }

    if (!t->pcm_data || t->sample_rate == 0 || t->num_frames == 0) return;
    uint64_t start_f64 = ((uint64_t)pos_ms * (uint64_t)t->sample_rate) / 1000ULL;
    if (start_f64 >= (uint64_t)t->num_frames) return;
    uint32_t start_f = (uint32_t)start_f64;
    uint32_t win_f = (uint32_t)(((uint64_t)window_ms * (uint64_t)t->sample_rate) / 1000ULL);
    if (win_f < CODEC_VIS_BARS) win_f = CODEC_VIS_BARS;
    uint32_t bucket = win_f / CODEC_VIS_BARS;
    if (bucket == 0) bucket = 1;
    uint32_t stride = bucket > 32u ? (bucket / 32u) : 1u;

    for (int b = 0; b < CODEC_VIS_BARS; b++) {
        uint32_t f0 = start_f + (uint32_t)b * bucket;
        if (f0 >= t->num_frames) break;
        uint32_t f1 = f0 + bucket;
        if (f1 > t->num_frames) f1 = t->num_frames;
        int32_t peak = 0;
        for (uint32_t f = f0; f < f1; f += stride) {
            int16_t s = codec_sample_s16_mono(t, f);
            int32_t a = s < 0 ? -s : s;
            if (a > peak) peak = a;
        }
        int32_t pct = (peak * 100) / 32767;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        bars[b] = (uint8_t)pct;
    }
}

/* ---- Video / animation decoders ---- */

void codec_video_free(video_stream_t *vs) {
    if (!vs) return;
    if (vs->frames) kfree(vs->frames);
    if (vs->cur_frame) kfree(vs->cur_frame);
    if (vs->prev_frame) kfree(vs->prev_frame);
    memset(vs, 0, sizeof(*vs));
    vs->cur_index = -1;
}

static inline uint32_t argb(uint8_t r, uint8_t g, uint8_t b) {
    return (0xFFu << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* ---- PPM (P6 binary RGB) ---- */

static bool ppm_skip_ws_comments(const uint8_t *d, uint32_t size, uint32_t *pos) {
    while (*pos < size) {
        uint8_t c = d[*pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            (*pos)++;
        } else if (c == '#') {
            while (*pos < size && d[*pos] != '\n') (*pos)++;
        } else {
            return true;
        }
    }
    return false;
}

static bool ppm_read_uint(const uint8_t *d, uint32_t size, uint32_t *pos, uint32_t *val) {
    if (!ppm_skip_ws_comments(d, size, pos)) return false;
    if (d[*pos] < '0' || d[*pos] > '9') return false;
    uint32_t v = 0;
    while (*pos < size && d[*pos] >= '0' && d[*pos] <= '9') {
        if (v > 100000u) return false;
        v = v * 10u + (uint32_t)(d[(*pos)++] - '0');
    }
    *val = v;
    return true;
}

static int open_ppm(const uint8_t *data, uint32_t size, video_stream_t *vs,
                    char *err, uint32_t err_cap) {
    uint32_t pos = 2;
    uint32_t w = 0, h = 0, maxval = 0;
    if (!ppm_read_uint(data, size, &pos, &w) ||
        !ppm_read_uint(data, size, &pos, &h) ||
        !ppm_read_uint(data, size, &pos, &maxval)) {
        str_copy(err, err_cap, "Invalid PPM header");
        return CODEC_ERR_INVALID;
    }
    if (pos >= size) {
        str_copy(err, err_cap, "Truncated PPM header");
        return CODEC_ERR_INVALID;
    }
    pos++; /* single whitespace byte after maxval */
    if (w == 0 || h == 0 || w > CODEC_MAX_VIDEO_W || h > CODEC_MAX_VIDEO_H ||
        maxval == 0 || maxval > 255u) {
        snprintf(err, err_cap, "PPM size/maxval out of range (%ux%u, max=%u)",
                 (unsigned)w, (unsigned)h, (unsigned)maxval);
        return CODEC_ERR_UNSUPPORTED;
    }
    uint32_t need = w * h * 3u;
    if (pos > size || need > size - pos) {
        str_copy(err, err_cap, "Truncated PPM pixel data");
        return CODEC_ERR_INVALID;
    }

    vs->frames = (video_frame_idx_t *)kmalloc(sizeof(video_frame_idx_t));
    vs->cur_frame = (uint32_t *)kmalloc((size_t)w * (size_t)h * 4u);
    if (!vs->frames || !vs->cur_frame) {
        codec_video_free(vs);
        str_copy(err, err_cap, "Out of memory for PPM frame");
        return CODEC_ERR_OOM;
    }
    memset(vs->frames, 0, sizeof(video_frame_idx_t));
    vs->frames[0].offset = pos;
    vs->frames[0].size = need;
    vs->frames[0].start_ms = 0;
    vs->frames[0].delay_ms = 0;
    vs->kind = MEDIA_VIDEO_PPM;
    vs->width = (uint16_t)w;
    vs->height = (uint16_t)h;
    vs->fps = 0;
    vs->bpp = 24;
    vs->frame_count = 1;
    vs->duration_ms = 0;
    vs->src_data = data;
    vs->src_size = size;
    vs->cur_index = -1;
    str_copy(vs->codec_name, sizeof(vs->codec_name), "PPM P6 RGB24");
    return CODEC_OK;
}

/* ---- MYV1 raw RGB/BGRX frame sequence ---- */

static int open_myv(const uint8_t *data, uint32_t size, video_stream_t *vs,
                    char *err, uint32_t err_cap) {
    if (size < 12) {
        str_copy(err, err_cap, "Truncated MYV1 header");
        return CODEC_ERR_INVALID;
    }
    uint16_t w = rd_le16(data + 4);
    uint16_t h = rd_le16(data + 6);
    uint16_t fps = rd_le16(data + 8);
    uint16_t frames = rd_le16(data + 10);
    if (w == 0 || h == 0 || w > CODEC_MAX_VIDEO_W || h > CODEC_MAX_VIDEO_H ||
        frames == 0 || frames > CODEC_MAX_MYV_FRAMES) {
        snprintf(err, err_cap, "Invalid MYV1 dimensions (%ux%u, %u frames)",
                 (unsigned)w, (unsigned)h, (unsigned)frames);
        return CODEC_ERR_INVALID;
    }
    if (fps == 0) fps = 15;
    uint32_t rem = size - 12u;
    uint64_t fbytes24 = (uint64_t)w * (uint64_t)h * 3ULL;
    uint64_t fbytes32 = (uint64_t)w * (uint64_t)h * 4ULL;
    uint32_t bpp = 24u;
    uint32_t fbytes = (uint32_t)fbytes24;
    if ((uint64_t)frames * fbytes32 == (uint64_t)rem) {
        bpp = 32u;
        fbytes = (uint32_t)fbytes32;
    } else if ((uint64_t)frames * fbytes24 > (uint64_t)rem) {
        str_copy(err, err_cap, "Truncated MYV1 frame data");
        return CODEC_ERR_INVALID;
    }

    vs->frames = (video_frame_idx_t *)kmalloc(sizeof(video_frame_idx_t) * frames);
    vs->cur_frame = (uint32_t *)kmalloc((size_t)w * (size_t)h * 4u);
    if (!vs->frames || !vs->cur_frame) {
        codec_video_free(vs);
        str_copy(err, err_cap, "Out of memory for MYV1 stream");
        return CODEC_ERR_OOM;
    }

    uint32_t delay = 1000u / (uint32_t)fps;
    if (delay == 0) delay = 16u;
    uint32_t t_ms = 0;
    for (uint32_t i = 0; i < frames; i++) {
        memset(&vs->frames[i], 0, sizeof(video_frame_idx_t));
        vs->frames[i].offset = 12u + i * fbytes;
        vs->frames[i].size = fbytes;
        vs->frames[i].start_ms = t_ms;
        vs->frames[i].delay_ms = delay;
        t_ms += delay;
    }

    vs->kind = MEDIA_VIDEO_MYV;
    vs->width = w;
    vs->height = h;
    vs->fps = fps;
    vs->bpp = (uint16_t)bpp;
    vs->frame_count = frames;
    vs->duration_ms = t_ms;
    vs->src_data = data;
    vs->src_size = size;
    vs->cur_index = -1;
    snprintf(vs->codec_name, sizeof(vs->codec_name), "MYV1 %s",
             bpp == 32u ? "BGRX32" : "RGB24");
    return CODEC_OK;
}

/* ---- AVI (RIFF/AVI , BI_RGB 8/24/32bpp & BI_RLE8) ---- */

static void avi_scan_movi(const uint8_t *data, uint32_t start, uint32_t end,
                          video_stream_t *vs, uint32_t *fcount,
                          uint32_t delay_ms, uint32_t *t_ms) {
    uint32_t p = start;
    while (p + 8 <= end) {
        const uint8_t *ch = data + p;
        uint32_t csize = rd_le32(ch + 4);
        uint32_t body = p + 8u;
        if (body > end) break;
        if (csize > end - body) break;

        if (fcc_eq(ch, "LIST") && csize >= 4 && fcc_eq(data + body, "rec ")) {
            avi_scan_movi(data, body + 4u, body + csize, vs, fcount, delay_ms, t_ms);
        } else if (ch[2] == 'd' && (ch[3] == 'c' || ch[3] == 'b')) {
            if (*fcount < CODEC_MAX_AVI_FRAMES && csize > 0) {
                video_frame_idx_t *fi = &vs->frames[*fcount];
                memset(fi, 0, sizeof(*fi));
                fi->offset = body;
                fi->size = csize;
                fi->start_ms = *t_ms;
                fi->delay_ms = delay_ms;
                *t_ms += delay_ms;
                (*fcount)++;
            }
        } else if (ch[2] == 'w' && ch[3] == 'b' && csize > 0) {
            if (!vs->has_audio || vs->avi_audio_offset == 0) {
                vs->has_audio = true;
                vs->avi_audio_offset = body;
                vs->avi_audio_bytes = csize;
            }
        }

        uint32_t step = 8u + csize + (csize & 1u);
        if (step < 8u || p + step <= p) break;
        p += step;
    }
}

static int open_avi(const uint8_t *data, uint32_t size, video_stream_t *vs,
                    char *err, uint32_t err_cap) {
    if (size < 12 || !fcc_eq(data, "RIFF") || !fcc_eq(data + 8, "AVI ")) {
        str_copy(err, err_cap, "Invalid AVI signature");
        return CODEC_ERR_INVALID;
    }

    uint32_t us_per_frame = 66667u; /* ~15 FPS fallback */
    int32_t bmp_w = 0, bmp_h = 0;
    uint16_t bpp = 0;
    uint32_t comp = CODEC_BI_RGB;
    bool got_vfmt = false;
    bool in_vids = false, in_auds = false;
    uint32_t movi_start = 0, movi_end = 0;

    /* Walk top-level RIFF chunks */
    uint32_t p = 12;
    while (p + 8 <= size) {
        const uint8_t *ch = data + p;
        uint32_t csize = rd_le32(ch + 4);
        uint32_t body = p + 8u;
        if (body > size) break;
        uint32_t cend = (csize > size - body) ? size : (body + csize);

        if (fcc_eq(ch, "LIST") && csize >= 4) {
            if (fcc_eq(data + body, "hdrl")) {
                /* Walk hdrl */
                uint32_t hp = body + 4u;
                while (hp + 8 <= cend) {
                    const uint8_t *hc = data + hp;
                    uint32_t hsz = rd_le32(hc + 4);
                    uint32_t hbody = hp + 8u;
                    if (hbody > cend) break;
                    uint32_t hend = (hsz > cend - hbody) ? cend : (hbody + hsz);
                    if (fcc_eq(hc, "avih") && hsz >= 40) {
                        uint32_t us = rd_le32(data + hbody);
                        if (us > 0) us_per_frame = us;
                    } else if (fcc_eq(hc, "LIST") && hsz >= 4 && fcc_eq(data + hbody, "strl")) {
                        in_vids = false;
                        in_auds = false;
                        uint32_t sp = hbody + 4u;
                        while (sp + 8 <= hend) {
                            const uint8_t *sc = data + sp;
                            uint32_t ssz = rd_le32(sc + 4);
                            uint32_t sbody = sp + 8u;
                            if (sbody > hend) break;
                            uint32_t send = (ssz > hend - sbody) ? hend : (sbody + ssz);
                            if (fcc_eq(sc, "strh") && ssz >= 8) {
                                in_vids = fcc_eq(data + sbody, "vids");
                                in_auds = fcc_eq(data + sbody, "auds");
                            } else if (fcc_eq(sc, "strf")) {
                                if (in_vids && ssz >= 40) {
                                    bmp_w = rd_le32s(data + sbody + 4);
                                    bmp_h = rd_le32s(data + sbody + 8);
                                    bpp   = rd_le16(data + sbody + 14);
                                    comp  = rd_le32(data + sbody + 16);
                                    got_vfmt = true;
                                    uint32_t hdr_sz = rd_le32(data + sbody);
                                    if (bpp == 8 && hdr_sz >= 40 && ssz > hdr_sz) {
                                        uint32_t pal_bytes = ssz - hdr_sz;
                                        uint32_t n = pal_bytes / 4u;
                                        if (n > 256u) n = 256u;
                                        for (uint32_t i = 0; i < n; i++) {
                                            uint32_t po = sbody + hdr_sz + i * 4u;
                                            if (po + 4 <= send) {
                                                vs->palette[i] = argb(data[po + 2], data[po + 1], data[po]);
                                            }
                                        }
                                        vs->palette_count = n;
                                    }
                                } else if (in_auds && ssz >= 16) {
                                    uint16_t afmt = rd_le16(data + sbody);
                                    if (afmt == 1u) {
                                        vs->has_audio = true;
                                        vs->audio_channels = rd_le16(data + sbody + 2);
                                        vs->audio_rate = rd_le32(data + sbody + 4);
                                        vs->audio_bits = rd_le16(data + sbody + 14);
                                    }
                                }
                            }
                            uint32_t sstep = 8u + ssz + (ssz & 1u);
                            if (sstep < 8u || sp + sstep <= sp) break;
                            sp += sstep;
                        }
                    }
                    uint32_t hstep = 8u + hsz + (hsz & 1u);
                    if (hstep < 8u || hp + hstep <= hp) break;
                    hp += hstep;
                }
            } else if (fcc_eq(data + body, "movi")) {
                movi_start = body + 4u;
                movi_end = cend;
            }
        }

        uint32_t step = 8u + csize + (csize & 1u);
        if (step < 8u || p + step <= p) break;
        p += step;
    }

    if (!got_vfmt) {
        str_copy(err, err_cap, "AVI missing video stream header");
        return CODEC_ERR_INVALID;
    }

    char fcc[5];
    if (!avi_fcc_supported(comp, fcc)) {
        const char *name = friendly_fourcc_name(comp);
        if (name) snprintf(err, err_cap, "Unsupported codec: %s in AVI", name);
        else snprintf(err, err_cap, "Unsupported codec: '%s' in AVI", fcc);
        return CODEC_ERR_UNSUPPORTED;
    }

    bool bottom_up = bmp_h > 0;
    uint32_t w = bmp_w > 0 ? (uint32_t)bmp_w : (uint32_t)(-bmp_w);
    uint32_t h = bmp_h > 0 ? (uint32_t)bmp_h : (uint32_t)(-bmp_h);
    if (w == 0 || h == 0 || w > CODEC_MAX_VIDEO_W || h > CODEC_MAX_VIDEO_H) {
        snprintf(err, err_cap, "AVI resolution unsupported (%ux%u)", (unsigned)w, (unsigned)h);
        return CODEC_ERR_UNSUPPORTED;
    }
    if (comp == CODEC_BI_RGB && bpp != 24u && bpp != 32u && bpp != 8u) {
        snprintf(err, err_cap, "Unsupported AVI bit depth (%u bpp)", (unsigned)bpp);
        return CODEC_ERR_UNSUPPORTED;
    }
    if (comp == CODEC_BI_RLE8 && bpp != 8u) {
        str_copy(err, err_cap, "AVI BI_RLE8 requires 8 bpp");
        return CODEC_ERR_UNSUPPORTED;
    }
    if (movi_start == 0 || movi_start >= movi_end) {
        str_copy(err, err_cap, "AVI missing movi chunk");
        return CODEC_ERR_INVALID;
    }

    vs->frames = (video_frame_idx_t *)kmalloc(sizeof(video_frame_idx_t) * CODEC_MAX_AVI_FRAMES);
    vs->cur_frame = (uint32_t *)kmalloc((size_t)w * (size_t)h * 4u);
    if (!vs->frames || !vs->cur_frame) {
        codec_video_free(vs);
        str_copy(err, err_cap, "Out of memory for AVI stream");
        return CODEC_ERR_OOM;
    }

    uint32_t delay_ms = us_per_frame / 1000u;
    if (delay_ms == 0) delay_ms = 33u;
    uint32_t fps = 1000u / delay_ms;
    if (fps == 0) fps = 1u;

    uint32_t fcount = 0, t_ms = 0;
    avi_scan_movi(data, movi_start, movi_end, vs, &fcount, delay_ms, &t_ms);
    if (fcount == 0) {
        codec_video_free(vs);
        str_copy(err, err_cap, "AVI contains no video frames");
        return CODEC_ERR_INVALID;
    }

    vs->kind = MEDIA_VIDEO_AVI;
    vs->width = (uint16_t)w;
    vs->height = (uint16_t)h;
    vs->fps = (uint16_t)fps;
    vs->bpp = bpp;
    vs->compression = comp;
    vs->frame_count = fcount;
    vs->duration_ms = t_ms;
    vs->bottom_up = bottom_up;
    vs->src_data = data;
    vs->src_size = size;
    vs->cur_index = -1;
    snprintf(vs->codec_name, sizeof(vs->codec_name), "AVI %s %ub",
             comp == CODEC_BI_RLE8 ? "RLE8" : "BI_RGB", (unsigned)bpp);
    return CODEC_OK;
}

static void decode_avi_rle8(const video_stream_t *vs, const uint8_t *src, uint32_t len,
                            uint32_t *dst) {
    uint32_t w = vs->width, h = vs->height;
    uint32_t fill = vs->palette_count > 0 ? vs->palette[0] : argb(0, 0, 0);
    for (uint32_t i = 0; i < w * h; i++) dst[i] = fill;

    uint32_t p = 0;
    uint32_t x = 0;
    uint32_t y = 0;
    while (p + 2 <= len && y < h) {
        uint8_t count = src[p++];
        uint8_t val   = src[p++];
        if (count > 0) {
            uint32_t c = vs->palette[val];
            uint32_t dy = vs->bottom_up ? (h - 1u - y) : y;
            uint32_t *row = dst + dy * w;
            for (uint32_t i = 0; i < count && x < w; i++) row[x++] = c;
        } else if (val == 0) {
            /* End of line */
            x = 0;
            y++;
        } else if (val == 1) {
            /* End of bitmap */
            break;
        } else if (val == 2) {
            /* Delta */
            if (p + 2 > len) break;
            x += src[p++];
            y += src[p++];
        } else {
            /* Absolute mode */
            uint32_t dy = vs->bottom_up ? (h - 1u - y) : y;
            uint32_t *row = dst + dy * w;
            for (uint32_t i = 0; i < val && p < len; i++) {
                uint8_t idx = src[p++];
                if (x < w) row[x++] = vs->palette[idx];
            }
            if (val & 1u) p++; /* pad to word boundary */
        }
    }
}

/* ---- Animated GIF (GIF87a / GIF89a, LZW decoder) ---- */

#define GIF_FLAG_TRANS      0x01u
#define GIF_FLAG_INTERLACED 0x02u
#define GIF_FLAG_LCT        0x04u

static uint32_t gif_read_subblocks_byte(const uint8_t *data, uint32_t size,
                                        uint32_t *pos, uint32_t *rem, bool *done) {
    if (*done) return 0;
    while (*rem == 0) {
        if (*pos >= size) { *done = true; return 0; }
        uint8_t blen = data[(*pos)++];
        if (blen == 0) { *done = true; return 0; }
        if (blen > size - *pos) { *done = true; return 0; }
        *rem = blen;
    }
    (*rem)--;
    return data[(*pos)++];
}

static int gif_decode_lzw(const uint8_t *data, uint32_t size, uint32_t offset,
                          uint8_t *out_idx, uint32_t max_pixels, uint32_t *out_count) {
    if (offset >= size) return CODEC_ERR_INVALID;
    uint32_t pos = offset;
    uint8_t min_code = data[pos++];
    if (min_code < 2u || min_code > 8u) return CODEC_ERR_INVALID;

    uint16_t *prefix = (uint16_t *)kmalloc(4096u * sizeof(uint16_t));
    uint8_t  *suffix = (uint8_t  *)kmalloc(4096u);
    uint8_t  *stack  = (uint8_t  *)kmalloc(4096u);
    if (!prefix || !suffix || !stack) {
        if (prefix) kfree(prefix);
        if (suffix) kfree(suffix);
        if (stack)  kfree(stack);
        return CODEC_ERR_OOM;
    }

    uint32_t clear_code = 1u << min_code;
    uint32_t eoi_code   = clear_code + 1u;
    uint32_t code_size  = (uint32_t)min_code + 1u;
    uint32_t code_mask  = (1u << code_size) - 1u;
    uint32_t avail      = eoi_code + 1u;
    int32_t  old_code   = -1;
    uint8_t  first_char = 0;

    uint32_t bit_buf = 0;
    uint32_t bit_cnt = 0;
    uint32_t blk_rem = 0;
    bool blk_done = false;
    uint32_t written = 0;

    while (written < max_pixels) {
        while (bit_cnt < code_size && !blk_done) {
            uint32_t b = gif_read_subblocks_byte(data, size, &pos, &blk_rem, &blk_done);
            if (!blk_done) {
                bit_buf |= (b << bit_cnt);
                bit_cnt += 8u;
            }
        }
        if (bit_cnt < code_size) break;
        uint32_t code = bit_buf & code_mask;
        bit_buf >>= code_size;
        bit_cnt -= code_size;

        if (code == clear_code) {
            code_size = (uint32_t)min_code + 1u;
            code_mask = (1u << code_size) - 1u;
            avail = eoi_code + 1u;
            old_code = -1;
            continue;
        }
        if (code == eoi_code) break;

        if (old_code < 0) {
            if (code >= clear_code) break;
            first_char = (uint8_t)code;
            out_idx[written++] = first_char;
            old_code = (int32_t)code;
            continue;
        }

        uint32_t in_code = code;
        uint32_t sp = 0;
        if (code == avail) {
            stack[sp++] = first_char;
            code = (uint32_t)old_code;
        } else if (code > avail) {
            break;
        }

        while (code >= clear_code && sp < 4096u) {
            stack[sp++] = suffix[code];
            code = prefix[code];
            if (code >= 4096u) break;
        }
        if (code >= 4096u || sp >= 4096u) break;
        first_char = (uint8_t)code;
        stack[sp++] = first_char;

        while (sp > 0 && written < max_pixels) {
            out_idx[written++] = stack[--sp];
        }

        if (avail < 4096u) {
            prefix[avail] = (uint16_t)old_code;
            suffix[avail] = first_char;
            avail++;
            if (avail == (1u << code_size) && code_size < 12u) {
                code_size++;
                code_mask = (1u << code_size) - 1u;
            }
        }
        old_code = (int32_t)in_code;
    }

    kfree(prefix);
    kfree(suffix);
    kfree(stack);
    *out_count = written;
    return CODEC_OK;
}

static uint32_t gif_skip_subblocks(const uint8_t *data, uint32_t size, uint32_t pos) {
    while (pos < size) {
        uint8_t blen = data[pos++];
        if (blen == 0) break;
        if (blen > size - pos) return size;
        pos += blen;
    }
    return pos;
}

static int open_gif(const uint8_t *data, uint32_t size, video_stream_t *vs,
                    char *err, uint32_t err_cap) {
    if (size < 14) {
        str_copy(err, err_cap, "Truncated GIF header");
        return CODEC_ERR_INVALID;
    }
    uint16_t w = rd_le16(data + 6);
    uint16_t h = rd_le16(data + 8);
    uint8_t packed = data[10];
    uint8_t bg_idx = data[11];

    if (w == 0 || h == 0 || w > CODEC_MAX_VIDEO_W || h > CODEC_MAX_VIDEO_H) {
        snprintf(err, err_cap, "GIF resolution unsupported (%ux%u)", (unsigned)w, (unsigned)h);
        return CODEC_ERR_UNSUPPORTED;
    }

    uint32_t pos = 13u;
    if (packed & 0x80u) {
        uint32_t gct_entries = 1u << ((packed & 0x07u) + 1u);
        uint32_t gct_bytes = gct_entries * 3u;
        if (gct_bytes > size - pos) {
            str_copy(err, err_cap, "Truncated GIF global color table");
            return CODEC_ERR_INVALID;
        }
        for (uint32_t i = 0; i < gct_entries; i++) {
            vs->palette[i] = argb(data[pos + i * 3u],
                                  data[pos + i * 3u + 1u],
                                  data[pos + i * 3u + 2u]);
        }
        vs->palette_count = gct_entries;
        pos += gct_bytes;
    }

    vs->frames = (video_frame_idx_t *)kmalloc(sizeof(video_frame_idx_t) * CODEC_MAX_GIF_FRAMES);
    vs->cur_frame = (uint32_t *)kmalloc((size_t)w * (size_t)h * 4u);
    if (!vs->frames || !vs->cur_frame) {
        codec_video_free(vs);
        str_copy(err, err_cap, "Out of memory for GIF stream");
        return CODEC_ERR_OOM;
    }

    uint32_t fcount = 0;
    uint32_t t_ms = 0;
    uint8_t gce_disposal = 0;
    bool gce_has_trans = false;
    uint8_t gce_trans_idx = 0;
    uint32_t gce_delay_ms = 100u;
    uint32_t loop_count = 0;
    bool need_prev = false;

    while (pos < size) {
        uint8_t intro = data[pos++];
        if (intro == 0x3Bu) break; /* trailer */
        if (intro == 0x21u) {
            if (pos >= size) break;
            uint8_t label = data[pos++];
            if (label == 0xF9u && pos + 6 <= size && data[pos] == 4u) {
                /* Graphic Control Extension */
                uint8_t gflags = data[pos + 1u];
                gce_disposal = (gflags >> 2) & 0x07u;
                gce_has_trans = (gflags & 0x01u) != 0;
                uint16_t delay_cs = rd_le16(data + pos + 2u);
                gce_delay_ms = (delay_cs < 2u) ? 100u : ((uint32_t)delay_cs * 10u);
                gce_trans_idx = data[pos + 4u];
                pos += 6u; /* block size (4) + 4 data + terminator (0) */
            } else if (label == 0xFFu && pos + 12 <= size && data[pos] == 11u) {
                /* Application extension (check NETSCAPE2.0 loop count) */
                bool is_ns = memcmp(data + pos + 1u, "NETSCAPE2.0", 11) == 0;
                pos += 12u;
                if (is_ns && pos + 4 <= size && data[pos] == 3u && data[pos + 1u] == 1u) {
                    loop_count = rd_le16(data + pos + 2u);
                }
                pos = gif_skip_subblocks(data, size, pos);
            } else {
                pos = gif_skip_subblocks(data, size, pos);
            }
        } else if (intro == 0x2Cu) {
            if (pos + 9u > size) break;
            uint16_t fx = rd_le16(data + pos);
            uint16_t fy = rd_le16(data + pos + 2u);
            uint16_t fw = rd_le16(data + pos + 4u);
            uint16_t fh = rd_le16(data + pos + 6u);
            uint8_t fpack = data[pos + 8u];
            pos += 9u;

            uint32_t lct_off = 0;
            uint16_t lct_entries = 0;
            uint8_t flags = 0;
            if (gce_has_trans) flags |= GIF_FLAG_TRANS;
            if (fpack & 0x40u) flags |= GIF_FLAG_INTERLACED;
            if (fpack & 0x80u) {
                lct_entries = (uint16_t)(1u << ((fpack & 0x07u) + 1u));
                uint32_t lct_bytes = (uint32_t)lct_entries * 3u;
                if (lct_bytes > size - pos) break;
                lct_off = pos;
                pos += lct_bytes;
                flags |= GIF_FLAG_LCT;
            }
            if (pos >= size) break;

            if (fcount < CODEC_MAX_GIF_FRAMES && fw > 0 && fh > 0) {
                video_frame_idx_t *fi = &vs->frames[fcount];
                memset(fi, 0, sizeof(*fi));
                fi->offset = pos;
                fi->start_ms = t_ms;
                fi->delay_ms = gce_delay_ms;
                fi->gx = fx;
                fi->gy = fy;
                fi->gw = fw;
                fi->gh = fh;
                fi->disposal = gce_disposal;
                fi->trans_idx = gce_trans_idx;
                fi->flags = flags;
                fi->lct_offset = lct_off;
                fi->lct_entries = lct_entries;
                if (gce_disposal == 3u) need_prev = true;
                t_ms += gce_delay_ms;
                fcount++;
            }

            /* Skip LZW minimum code size + sub-blocks */
            pos++;
            pos = gif_skip_subblocks(data, size, pos);

            /* Reset GCE defaults for next image */
            gce_disposal = 0;
            gce_has_trans = false;
            gce_trans_idx = 0;
            gce_delay_ms = 100u;
        } else {
            break;
        }
    }

    if (fcount == 0) {
        codec_video_free(vs);
        str_copy(err, err_cap, "GIF contains no image frames");
        return CODEC_ERR_INVALID;
    }

    if (need_prev) {
        vs->prev_frame = (uint32_t *)kmalloc((size_t)w * (size_t)h * 4u);
    }

    vs->kind = MEDIA_VIDEO_GIF;
    vs->width = w;
    vs->height = h;
    vs->fps = 0; /* variable frame delay */
    vs->bpp = 8;
    vs->frame_count = fcount;
    vs->duration_ms = fcount == 1 ? 0 : t_ms;
    vs->loop_count = loop_count;
    vs->gif_bg_idx = bg_idx;
    vs->src_data = data;
    vs->src_size = size;
    vs->cur_index = -1;
    snprintf(vs->codec_name, sizeof(vs->codec_name), "GIF LZW (%u f)", (unsigned)fcount);
    return CODEC_OK;
}

static void gif_apply_frame(video_stream_t *vs, uint32_t idx) {
    const video_frame_idx_t *fi = &vs->frames[idx];
    uint32_t w = vs->width, h = vs->height;
    uint32_t bg = (vs->gif_bg_idx < vs->palette_count) ?
                  vs->palette[vs->gif_bg_idx] : argb(0, 0, 0);

    /* Apply previous frame's disposal */
    if (idx == 0) {
        for (uint32_t i = 0; i < w * h; i++) vs->cur_frame[i] = bg;
    } else {
        const video_frame_idx_t *pf = &vs->frames[idx - 1u];
        if (pf->disposal == 2u) {
            for (uint32_t ry = 0; ry < pf->gh; ry++) {
                uint32_t dy = pf->gy + ry;
                if (dy >= h) break;
                for (uint32_t rx = 0; rx < pf->gw; rx++) {
                    uint32_t dx = pf->gx + rx;
                    if (dx >= w) break;
                    vs->cur_frame[dy * w + dx] = bg;
                }
            }
        } else if (pf->disposal == 3u && vs->prev_frame) {
            memcpy(vs->cur_frame, vs->prev_frame, (size_t)w * (size_t)h * 4u);
        }
    }

    if (fi->disposal == 3u && vs->prev_frame) {
        memcpy(vs->prev_frame, vs->cur_frame, (size_t)w * (size_t)h * 4u);
    }

    uint32_t npix = (uint32_t)fi->gw * (uint32_t)fi->gh;
    if (npix == 0 || npix > CODEC_MAX_VIDEO_W * CODEC_MAX_VIDEO_H) return;
    uint8_t *indices = (uint8_t *)kmalloc(npix);
    if (!indices) return;

    uint32_t got = 0;
    if (gif_decode_lzw(vs->src_data, vs->src_size, fi->offset, indices, npix, &got) != CODEC_OK) {
        kfree(indices);
        return;
    }

    uint32_t pal[256];
    const uint32_t *active_pal = vs->palette;
    uint32_t active_n = vs->palette_count;
    if ((fi->flags & GIF_FLAG_LCT) && fi->lct_entries > 0 && fi->lct_entries <= 256u) {
        for (uint32_t i = 0; i < fi->lct_entries; i++) {
            uint32_t o = fi->lct_offset + i * 3u;
            if (o + 3u <= vs->src_size) {
                pal[i] = argb(vs->src_data[o], vs->src_data[o + 1u], vs->src_data[o + 2u]);
            }
        }
        active_pal = pal;
        active_n = fi->lct_entries;
    }

    bool has_trans = (fi->flags & GIF_FLAG_TRANS) != 0;
    bool interlaced = (fi->flags & GIF_FLAG_INTERLACED) != 0;
    static const uint8_t ip_start[4] = { 0, 4, 2, 1 };
    static const uint8_t ip_step[4]  = { 8, 8, 4, 2 };

    if (!interlaced) {
        for (uint32_t ry = 0; ry < fi->gh; ry++) {
            uint32_t dy = fi->gy + ry;
            if (dy >= h) break;
            for (uint32_t rx = 0; rx < fi->gw; rx++) {
                uint32_t si = ry * fi->gw + rx;
                if (si >= got) break;
                uint32_t dx = fi->gx + rx;
                if (dx >= w) continue;
                uint8_t ci = indices[si];
                if (has_trans && ci == fi->trans_idx) continue;
                if (ci < active_n) vs->cur_frame[dy * w + dx] = active_pal[ci];
            }
        }
    } else {
        uint32_t src_row = 0;
        for (int pass = 0; pass < 4; pass++) {
            for (uint32_t ry = ip_start[pass]; ry < fi->gh; ry += ip_step[pass]) {
                uint32_t dy = fi->gy + ry;
                if (dy < h) {
                    for (uint32_t rx = 0; rx < fi->gw; rx++) {
                        uint32_t si = src_row * fi->gw + rx;
                        if (si >= got) break;
                        uint32_t dx = fi->gx + rx;
                        if (dx >= w) continue;
                        uint8_t ci = indices[si];
                        if (has_trans && ci == fi->trans_idx) continue;
                        if (ci < active_n) vs->cur_frame[dy * w + dx] = active_pal[ci];
                    }
                }
                src_row++;
            }
        }
    }

    kfree(indices);
}

/* ---- Public video API ---- */

int codec_video_open(const uint8_t *data, uint32_t size, const char *filename,
                     video_stream_t *out, char *err_buf, uint32_t err_cap) {
    if (!data || !out || size == 0) {
        str_copy(err_buf, err_cap, "Empty or invalid video buffer");
        return CODEC_ERR_INVALID;
    }
    memset(out, 0, sizeof(*out));
    out->cur_index = -1;

    media_probe_t probe;
    codec_probe(data, size, filename, &probe);
    if (!probe.supported) {
        str_copy(err_buf, err_cap, probe.detail);
        return CODEC_ERR_UNSUPPORTED;
    }

    int rc = CODEC_ERR_UNSUPPORTED;
    switch (probe.kind) {
    case MEDIA_VIDEO_AVI: rc = open_avi(data, size, out, err_buf, err_cap); break;
    case MEDIA_VIDEO_GIF: rc = open_gif(data, size, out, err_buf, err_cap); break;
    case MEDIA_VIDEO_PPM: rc = open_ppm(data, size, out, err_buf, err_cap); break;
    case MEDIA_VIDEO_MYV: rc = open_myv(data, size, out, err_buf, err_cap); break;
    default:
        str_copy(err_buf, err_cap, "Unsupported video format");
        return CODEC_ERR_UNSUPPORTED;
    }
    if (rc != CODEC_OK) return rc;
    return codec_video_decode_frame(out, 0);
}

int codec_video_decode_frame(video_stream_t *vs, uint32_t frame_idx) {
    if (!vs || !vs->cur_frame || !vs->frames || frame_idx >= vs->frame_count) {
        return CODEC_ERR_INVALID;
    }
    if ((int)frame_idx == vs->cur_index) return CODEC_OK;

    const video_frame_idx_t *fi = &vs->frames[frame_idx];
    uint32_t w = vs->width, h = vs->height;
    if (fi->offset > vs->src_size || fi->size > vs->src_size - fi->offset) {
        return CODEC_ERR_INVALID;
    }
    const uint8_t *src = vs->src_data + fi->offset;

    if (vs->kind == MEDIA_VIDEO_PPM) {
        for (uint32_t i = 0; i < w * h; i++) {
            vs->cur_frame[i] = argb(src[i * 3u], src[i * 3u + 1u], src[i * 3u + 2u]);
        }
        vs->cur_index = (int)frame_idx;
        return CODEC_OK;
    }

    if (vs->kind == MEDIA_VIDEO_MYV) {
        if (vs->bpp == 32u) {
            for (uint32_t i = 0; i < w * h; i++) {
                vs->cur_frame[i] = argb(src[i * 4u + 2u], src[i * 4u + 1u], src[i * 4u]);
            }
        } else {
            for (uint32_t i = 0; i < w * h; i++) {
                vs->cur_frame[i] = argb(src[i * 3u], src[i * 3u + 1u], src[i * 3u + 2u]);
            }
        }
        vs->cur_index = (int)frame_idx;
        return CODEC_OK;
    }

    if (vs->kind == MEDIA_VIDEO_AVI) {
        if (vs->compression == CODEC_BI_RLE8) {
            decode_avi_rle8(vs, src, fi->size, vs->cur_frame);
        } else {
            uint32_t bytes_pp = (uint32_t)vs->bpp / 8u;
            uint32_t stride = (w * bytes_pp + 3u) & ~3u;
            for (uint32_t y = 0; y < h; y++) {
                uint32_t dy = vs->bottom_up ? (h - 1u - y) : y;
                uint32_t row_off = y * stride;
                if (row_off >= fi->size) break;
                uint32_t *dst_row = vs->cur_frame + dy * w;
                const uint8_t *srow = src + row_off;
                uint32_t avail_px = (fi->size - row_off) / (bytes_pp ? bytes_pp : 1u);
                uint32_t copy_w = w < avail_px ? w : avail_px;
                if (vs->bpp == 24u) {
                    for (uint32_t x = 0; x < copy_w; x++) {
                        dst_row[x] = argb(srow[x * 3u + 2u], srow[x * 3u + 1u], srow[x * 3u]);
                    }
                } else if (vs->bpp == 32u) {
                    for (uint32_t x = 0; x < copy_w; x++) {
                        dst_row[x] = argb(srow[x * 4u + 2u], srow[x * 4u + 1u], srow[x * 4u]);
                    }
                } else if (vs->bpp == 8u) {
                    for (uint32_t x = 0; x < copy_w; x++) {
                        dst_row[x] = vs->palette[srow[x]];
                    }
                }
            }
        }
        vs->cur_index = (int)frame_idx;
        return CODEC_OK;
    }

    if (vs->kind == MEDIA_VIDEO_GIF) {
        uint32_t start = (vs->cur_index >= 0 && (int)frame_idx > vs->cur_index)
                         ? (uint32_t)vs->cur_index + 1u : 0u;
        for (uint32_t i = start; i <= frame_idx; i++) {
            gif_apply_frame(vs, i);
        }
        vs->cur_index = (int)frame_idx;
        return CODEC_OK;
    }

    return CODEC_ERR_UNSUPPORTED;
}

int codec_video_frame_at_ms(const video_stream_t *vs, uint32_t pos_ms) {
    if (!vs || !vs->frames || vs->frame_count == 0) return -1;
    if (vs->frame_count == 1) return 0;
    for (uint32_t i = 0; i < vs->frame_count; i++) {
        uint32_t s = vs->frames[i].start_ms;
        uint32_t d = vs->frames[i].delay_ms ? vs->frames[i].delay_ms : 1u;
        if (pos_ms >= s && pos_ms < s + d) return (int)i;
    }
    return (int)(vs->frame_count - 1u);
}
