#ifndef MEDIA_SRV_H
#define MEDIA_SRV_H

#include "../include/types.h"

#define AUDIO_MAX_STREAMS 8
#define AUDIO_DEV_SPEAKER 0
#define AUDIO_DEV_HDMI    1
#define AUDIO_DEV_USB     2
#define AUDIO_DEV_HEADPH  3

typedef struct audio_stream {
    uint8_t  used;
    uint32_t app_pid;
    uint8_t  volume_pct;
    uint8_t  muted;
    uint16_t period_frames; /* low-latency period, e.g. 64/128 */
} audio_stream_t;

typedef struct hw_video_dec {
    uint8_t  active;
    uint8_t  codec; /* 1=H264, 2=VP9, 3=AV1 */
    uint16_t width;
    uint16_t height;
    uint32_t frames_decoded;
} hw_video_dec_t;

typedef struct ipp_job {
    uint32_t job_id;
    uint16_t op_id; /* 0x0002=Print-Job, 0x000B=Get-Printer-Attributes */
    char     printer_uri[48];
    uint32_t bytes;
    uint8_t  state;
} ipp_job_t;

void media_srv_init(void);
int  audio_stream_open(uint32_t pid, uint16_t period_frames);
int  audio_stream_set_volume(int stream_id, uint8_t pct, int muted);
int  audio_mix_two(int s0, const int16_t *in0, int s1, const int16_t *in1,
                   int16_t *out, size_t samples);
void audio_set_device_plug(int dev_type, int plugged);
int  audio_get_active_device(void);

int  hw_vdec_open(hw_video_dec_t *dec, uint8_t codec, uint16_t w, uint16_t h);
int  hw_vdec_decode_slice(hw_video_dec_t *dec, const uint8_t *nal, size_t len);

int  ipp_build_request(uint16_t op_id, uint32_t req_id, const char *uri,
                       uint8_t *out, size_t cap);

#endif
