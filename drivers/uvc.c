#include "uvc.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static uvc_camera_t g_uvc;
static uint32_t g_cur_frame_off = 0;

void uvc_init(void) {
#ifdef MYOS_HOST_TEST
    memset(&g_uvc, 0, sizeof(g_uvc));
    g_cur_frame_off = 0;
#else
    if (!g_uvc.present) {
        memset(&g_uvc, 0, sizeof(g_uvc));
        g_cur_frame_off = 0;
        driver_register("uvc", "media", "none", "USB webcam (UVC) not attached");
    } else {
        driver_register("uvc", "media", "ready", "USB Video Class (UVC) Webcam Driver");
    }
#endif
}

int uvc_negotiate(uint16_t width, uint16_t height, uint8_t fps, uint8_t format,
                  uvc_probe_ctrl_t *out_probe) {
    if (!width || !height || !fps) return -1;
    g_uvc.present = 1;
    g_uvc.streaming = 1;
    g_uvc.width = width;
    g_uvc.height = height;
    g_uvc.fps = fps;
    g_uvc.format = format;
    g_cur_frame_off = 0;

    if (out_probe) {
        memset(out_probe, 0, sizeof(*out_probe));
        out_probe->bmHint = 1;
        out_probe->bFormatIndex = format;
        out_probe->bFrameIndex = 1;
        out_probe->dwFrameInterval = 10000000U / fps;
        out_probe->dwMaxVideoFrameSize = (uint32_t)width * height * 2U;
        out_probe->dwMaxPayloadTransferSize = 3072U;
    }
    return 0;
}

int uvc_ingest_payload(const uint8_t *pkt, size_t len) {
    if (!g_uvc.streaming || !pkt || len < 2) return -1;
    uint8_t hlen = pkt[0];
    uint8_t flags = pkt[1];
    if (hlen < 2 || hlen > len || (flags & UVC_BFH_ERR)) return -1;

    size_t payload_len = len - hlen;
    if (payload_len > 0 && g_cur_frame_off + payload_len <= sizeof(g_uvc.frame_buf)) {
        memcpy(g_uvc.frame_buf + g_cur_frame_off, pkt + hlen, payload_len);
        g_cur_frame_off += (uint32_t)payload_len;
    }
    if (flags & UVC_BFH_EOF) {
        g_uvc.last_frame_bytes = g_cur_frame_off;
        g_uvc.frame_count++;
        g_cur_frame_off = 0;
        return 1; /* Frame complete */
    }
    return 0;
}

const uvc_camera_t *uvc_get_camera(void) { return &g_uvc; }
