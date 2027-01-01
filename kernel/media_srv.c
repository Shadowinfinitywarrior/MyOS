#include "media_srv.h"
#include "../lib/string.h"

static audio_stream_t g_streams[AUDIO_MAX_STREAMS];
static uint8_t g_plugged[4] = {1, 0, 0, 0}; /* Speaker always present */
static int g_active_dev = AUDIO_DEV_SPEAKER;

void media_srv_init(void) {
    memset(g_streams, 0, sizeof(g_streams));
    g_plugged[0] = 1; g_plugged[1] = 0; g_plugged[2] = 0; g_plugged[3] = 0;
    g_active_dev = AUDIO_DEV_SPEAKER;
}

int audio_stream_open(uint32_t pid, uint16_t period_frames) {
    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        if (!g_streams[i].used) {
            g_streams[i].used = 1;
            g_streams[i].app_pid = pid;
            g_streams[i].volume_pct = 100;
            g_streams[i].muted = 0;
            g_streams[i].period_frames = period_frames ? period_frames : 128;
            return i;
        }
    }
    return -1;
}

int audio_stream_set_volume(int stream_id, uint8_t pct, int muted) {
    if (stream_id < 0 || stream_id >= AUDIO_MAX_STREAMS || !g_streams[stream_id].used) return -1;
    if (pct > 100) pct = 100;
    g_streams[stream_id].volume_pct = pct;
    g_streams[stream_id].muted = muted ? 1U : 0U;
    return 0;
}

int audio_mix_two(int s0, const int16_t *in0, int s1, const int16_t *in1,
                  int16_t *out, size_t samples) {
    if (!in0 || !in1 || !out || s0 < 0 || s1 < 0 ||
        s0 >= AUDIO_MAX_STREAMS || s1 >= AUDIO_MAX_STREAMS) return -1;
    int32_t v0 = g_streams[s0].muted ? 0 : g_streams[s0].volume_pct;
    int32_t v1 = g_streams[s1].muted ? 0 : g_streams[s1].volume_pct;
    for (size_t i = 0; i < samples; i++) {
        int32_t sum = ((int32_t)in0[i] * v0 + (int32_t)in1[i] * v1) / 100;
        if (sum > 32767) sum = 32767;
        if (sum < -32768) sum = -32768;
        out[i] = (int16_t)sum;
    }
    return 0;
}

void audio_set_device_plug(int dev_type, int plugged) {
    if (dev_type < 0 || dev_type >= 4) return;
    g_plugged[dev_type] = plugged ? 1U : 0U;
    /* Priority: Headphones > USB > HDMI > Speaker */
    if (g_plugged[AUDIO_DEV_HEADPH]) g_active_dev = AUDIO_DEV_HEADPH;
    else if (g_plugged[AUDIO_DEV_USB]) g_active_dev = AUDIO_DEV_USB;
    else if (g_plugged[AUDIO_DEV_HDMI]) g_active_dev = AUDIO_DEV_HDMI;
    else g_active_dev = AUDIO_DEV_SPEAKER;
}

int audio_get_active_device(void) { return g_active_dev; }

int hw_vdec_open(hw_video_dec_t *dec, uint8_t codec, uint16_t w, uint16_t h) {
    if (!dec || !w || !h) return -1;
    memset(dec, 0, sizeof(*dec));
    dec->active = 1;
    dec->codec = codec;
    dec->width = w;
    dec->height = h;
    return 0;
}

int hw_vdec_decode_slice(hw_video_dec_t *dec, const uint8_t *nal, size_t len) {
    if (!dec || !dec->active || !nal || len < 4) return -1;
    dec->frames_decoded++;
    return 0;
}

int ipp_build_request(uint16_t op_id, uint32_t req_id, const char *uri,
                      uint8_t *out, size_t cap) {
    if (!uri || !out) return -1;
    size_t ulen = strlen(uri);
    size_t needed = 12 + ulen;
    if (cap < needed) return -1;
    out[0] = 2; out[1] = 0; /* IPP 2.0 */
    out[2] = (uint8_t)(op_id >> 8); out[3] = (uint8_t)(op_id & 0xFFU);
    out[4] = (uint8_t)(req_id >> 24); out[5] = (uint8_t)(req_id >> 16);
    out[6] = (uint8_t)(req_id >> 8);  out[7] = (uint8_t)(req_id & 0xFFU);
    out[8] = 0x01; /* operation-attributes-tag */
    out[9] = 0x45; /* uri tag */
    out[10] = 0;
    out[11] = (uint8_t)(ulen & 0xFFU);
    memcpy(out + 12, uri, ulen);
    return (int)needed;
}
