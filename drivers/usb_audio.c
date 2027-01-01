#include "usb_audio.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static usb_audio_dev_t g_ua;

void usb_audio_init(void) {
#ifdef MYOS_HOST_TEST
    memset(&g_ua, 0, sizeof(g_ua));
    g_ua.volume_pct = 80;
#else
    if (!g_ua.present) {
        memset(&g_ua, 0, sizeof(g_ua));
        g_ua.volume_pct = 80;
        driver_register("usb_audio", "audio", "none", "USB audio device not attached");
    } else {
        driver_register("usb_audio", "audio", "ready", "USB Audio Class (UAC1/UAC2) Driver");
    }
#endif
}

int usb_audio_attach(uint8_t slot_id, uint8_t ep_iso, uint8_t channels,
                     uint8_t bit_depth, uint32_t sample_rate) {
    if (!channels || !bit_depth || !sample_rate) return -1;
    g_ua.present = 1;
    g_ua.slot_id = slot_id;
    g_ua.ep_iso_out = ep_iso;
    g_ua.channels = channels;
    g_ua.bit_depth = bit_depth;
    g_ua.sample_rate = sample_rate;
    return 0;
}

int usb_audio_set_volume(uint8_t pct, int muted) {
    if (pct > 100U) pct = 100U;
    g_ua.volume_pct = pct;
    g_ua.muted = muted ? 1U : 0U;
    return 0;
}

int usb_audio_write_pcm(const void *pcm, size_t bytes) {
    if (!g_ua.present || !pcm || bytes == 0) return -1;
    uint32_t frame_sz = (uint32_t)g_ua.channels * ((uint32_t)g_ua.bit_depth / 8U);
    if (frame_sz == 0) return -1;
    g_ua.frames_queued += bytes / frame_sz;
    return (int)bytes;
}

const usb_audio_dev_t *usb_audio_get(void) { return &g_ua; }
