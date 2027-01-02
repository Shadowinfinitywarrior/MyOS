/* Ring 3 media decoder wrapper over vendored stb_image + dr_libs.
 * Compiled separately into build/third_party/ (never linked into kernel.bin). */
#include <stdint.h>
#include <stddef.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "stb/stb_image.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_libs/dr_mp3.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "dr_libs/dr_flac.h"

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "dr_libs/dr_wav.h"

uint8_t *myos_decode_image_rgba(const uint8_t *data, int len, int *w, int *h) {
    if (!data || len <= 0 || !w || !h) return NULL;
    int comp = 0;
    return stbi_load_from_memory(data, len, w, h, &comp, 4);
}

void myos_free_image(uint8_t *pixels) {
    if (pixels) stbi_image_free(pixels);
}

int16_t *myos_decode_mp3_pcm16(const uint8_t *data, size_t len,
                               uint32_t *sample_rate, uint32_t *channels,
                               uint64_t *frames) {
    if (!data || len == 0) return NULL;
    drmp3_config cfg;
    drmp3_uint64 fc = 0;
    drmp3_int16 *pcm = drmp3_open_memory_and_read_pcm_frames_s16(data, len, &cfg, &fc, NULL);
    if (!pcm) return NULL;
    if (sample_rate) *sample_rate = cfg.sampleRate;
    if (channels) *channels = cfg.channels;
    if (frames) *frames = (uint64_t)fc;
    return pcm;
}

int16_t *myos_decode_flac_pcm16(const uint8_t *data, size_t len,
                                uint32_t *sample_rate, uint32_t *channels,
                                uint64_t *frames) {
    if (!data || len == 0) return NULL;
    unsigned int ch = 0, sr = 0;
    drflac_uint64 fc = 0;
    drflac_int16 *pcm = drflac_open_memory_and_read_pcm_frames_s16(data, len, &ch, &sr, &fc, NULL);
    if (!pcm) return NULL;
    if (sample_rate) *sample_rate = sr;
    if (channels) *channels = ch;
    if (frames) *frames = (uint64_t)fc;
    return pcm;
}

int16_t *myos_decode_wav_pcm16(const uint8_t *data, size_t len,
                               uint32_t *sample_rate, uint32_t *channels,
                               uint64_t *frames) {
    if (!data || len == 0) return NULL;
    unsigned int ch = 0, sr = 0;
    drwav_uint64 fc = 0;
    drwav_int16 *pcm = drwav_open_memory_and_read_pcm_frames_s16(data, len, &ch, &sr, &fc, NULL);
    if (!pcm) return NULL;
    if (sample_rate) *sample_rate = sr;
    if (channels) *channels = ch;
    if (frames) *frames = (uint64_t)fc;
    return pcm;
}
