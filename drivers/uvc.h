#ifndef UVC_H
#define UVC_H

#include "../include/types.h"

#define UVC_FMT_YUY2  1
#define UVC_FMT_MJPEG 2

#define UVC_BFH_FID (1U << 0)
#define UVC_BFH_EOF (1U << 1)
#define UVC_BFH_ERR (1U << 6)

typedef struct uvc_probe_ctrl {
    uint16_t bmHint;
    uint8_t  bFormatIndex;
    uint8_t  bFrameIndex;
    uint32_t dwFrameInterval;
    uint16_t wKeyFrameRate;
    uint16_t wPFrameRate;
    uint16_t wCompQuality;
    uint16_t wCompWindowSize;
    uint16_t wDelay;
    uint32_t dwMaxVideoFrameSize;
    uint32_t dwMaxPayloadTransferSize;
} PACKED uvc_probe_ctrl_t;

typedef struct uvc_camera {
    uint8_t  present;
    uint8_t  streaming;
    uint16_t width;
    uint16_t height;
    uint8_t  fps;
    uint8_t  format;
    uint32_t frame_count;
    uint32_t last_frame_bytes;
    uint8_t  frame_buf[4096];
} uvc_camera_t;

void uvc_init(void);
int  uvc_negotiate(uint16_t width, uint16_t height, uint8_t fps, uint8_t format,
                   uvc_probe_ctrl_t *out_probe);
int  uvc_ingest_payload(const uint8_t *pkt, size_t len);
const uvc_camera_t *uvc_get_camera(void);

#endif
