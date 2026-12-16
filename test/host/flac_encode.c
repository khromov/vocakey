/* A 16-bit mono WAV to FLAC as the device encodes its clip
 * (main/flac_upload.cpp, over esphome/micro-flac): for interop.py (ffmpeg
 * decodes it, when installed) and for the VocaKey server's test fixtures
 * (web/scripts/flac-fixtures.ts).
 *
 *   ./flac_encode in.wav out.flac      prints: wav bytes, flac bytes */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flac_upload.h"

static unsigned rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }
static unsigned rd16(const unsigned char *p) { return p[0] | p[1] << 8; }

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s in.wav out.flac\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (f == NULL) return 1;
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc((size_t)len);
    if (b == NULL || fread(b, 1, (size_t)len, f) != (size_t)len) return 1;
    fclose(f);
    if (len < 12 || memcmp(b, "RIFF", 4) != 0 || memcmp(b + 8, "WAVE", 4) != 0) return 1;

    unsigned rate = 0;
    const int16_t *pcm = NULL;
    uint32_t n = 0;
    for (const unsigned char *p = b + 12; p + 8 <= b + len;) {
        const unsigned l = rd32(p + 4);
        if ((size_t)(b + len - (p + 8)) < l) break;
        if (memcmp(p, "fmt ", 4) == 0 && l >= 16) {
            if (rd16(p + 8) != 1 || rd16(p + 10) != 1 || rd16(p + 22) != 16) {
                fprintf(stderr, "not 16-bit mono PCM\n");
                return 1;
            }
            rate = rd32(p + 12);
        } else if (memcmp(p, "data", 4) == 0) {
            pcm = (const int16_t *)(p + 8); /* little-endian host */
            n   = l / 2;
            break;
        }
        p += 8 + l + (l & 1);
    }
    if (pcm == NULL || rate == 0) return 1;

    int16_t *x    = malloc((size_t)n * 2 + 2); /* aligned */
    void *state   = malloc(flac_upload_state_size());
    uint8_t *out  = malloc((size_t)n * 2 + FLAC_UPLOAD_HEADER + ((size_t)n / FLAC_UPLOAD_BLOCK + 1) * 64 + FLAC_UPLOAD_FRAME_CAP);
    if (x == NULL || state == NULL || out == NULL) return 1;
    memcpy(x, pcm, (size_t)n * 2);
    if (!flac_upload_begin(state, rate, n, out)) return 1;
    size_t pos = FLAC_UPLOAD_HEADER, k;
    while ((k = flac_upload_frame(state, x, out + pos, FLAC_UPLOAD_FRAME_CAP)) > 0) pos += k;
    if (flac_upload_left(state) != 0) return 1;

    f = fopen(argv[2], "wb");
    if (f == NULL || fwrite(out, 1, pos, f) != pos) return 1;
    fclose(f);
    printf("%ld %zu\n", len, pos);
    return 0;
}
