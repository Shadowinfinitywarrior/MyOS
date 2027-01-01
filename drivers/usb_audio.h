#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#include "../include/types.h"

#define UAC_CLASS_AUDIO 0x01U

typedef struct usb_audio_dev {
    uint8_t  present;
    uint8_t  slot_id;
    uint8_t  ep_iso_out;
    uint8_t  channels;
    uint8_t  bit_depth;
    uint32_t sample_rate;
    uint8_t  muted;
    uint8_t  volume_pct;
    uint64_t frames_queued;
} usb_audio_dev_t;

void usb_audio_init(void);
int  usb_audio_attach(uint8_t slot_id, uint8_t ep_iso, uint8_t channels,
                      uint8_t bit_depth, uint32_t sample_rate);
int  usb_audio_set_volume(uint8_t pct, int muted);
int  usb_audio_write_pcm(const void *pcm, size_t bytes);
const usb_audio_dev_t *usb_audio_get(void);

#endif
