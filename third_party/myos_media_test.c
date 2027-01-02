#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

extern uint8_t *myos_decode_image_rgba(const uint8_t *data, int len, int *w, int *h);
extern void myos_free_image(uint8_t *pixels);
extern int16_t *myos_decode_mp3_pcm16(const uint8_t *data, size_t len,
                                       uint32_t *sr, uint32_t *ch, uint64_t *fc);
extern int16_t *myos_decode_flac_pcm16(const uint8_t *data, size_t len,
                                        uint32_t *sr, uint32_t *ch, uint64_t *fc);
extern int16_t *myos_decode_wav_pcm16(const uint8_t *data, size_t len,
                                       uint32_t *sr, uint32_t *ch, uint64_t *fc);

int main(void) {
    /* Minimal valid 1x1 24-bit BMP (58 bytes) */
    uint8_t bmp[58] = {
        'B','M', 58,0,0,0, 0,0,0,0, 54,0,0,0,
        40,0,0,0, 1,0,0,0, 1,0,0,0, 1,0, 24,0,
        0,0,0,0, 4,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        0x11, 0x22, 0x33, 0x00
    };
    int w = 0, h = 0;
    uint8_t *px = myos_decode_image_rgba(bmp, sizeof(bmp), &w, &h);
    if (!px || w != 1 || h != 1 || px[0] != 0x33 || px[1] != 0x22 || px[2] != 0x11) {
        fprintf(stderr, "FAIL: stb_image BMP decode\n");
        return 1;
    }
    myos_free_image(px);
    printf("PASS: stb_image decoded 1x1 BMP (RGB=%02x%02x%02x)\n", 0x33, 0x22, 0x11);

    /* Minimal valid 4-sample 16-bit mono WAV (52 bytes) */
    uint8_t wav[52] = {
        'R','I','F','F', 44,0,0,0, 'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0, 1,0,
        0x40,0x1f,0,0, 0x80,0x3e,0,0, 2,0, 16,0,
        'd','a','t','a', 8,0,0,0,
        0x00,0x00, 0x00,0x10, 0x00,0x20, 0x00,0x30
    };
    uint32_t sr = 0, ch = 0; uint64_t fc = 0;
    int16_t *pcm = myos_decode_wav_pcm16(wav, sizeof(wav), &sr, &ch, &fc);
    if (!pcm || sr != 8000 || ch != 1 || fc != 4) {
        fprintf(stderr, "FAIL: dr_wav decode\n");
        return 1;
    }
    free(pcm);
    printf("PASS: dr_wav decoded 4 frames @ %u Hz mono\n", sr);

    /* Verify MP3/FLAC decoders cleanly reject garbage input */
    uint8_t junk[8] = {1,2,3,4,5,6,7,8};
    if (myos_decode_mp3_pcm16(junk, sizeof(junk), &sr, &ch, &fc) != NULL) return 1;
    if (myos_decode_flac_pcm16(junk, sizeof(junk), &sr, &ch, &fc) != NULL) return 1;
    printf("PASS: dr_mp3 + dr_flac linked and rejected invalid input cleanly\n");
    return 0;
}
