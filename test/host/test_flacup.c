/* main/flac_upload.cpp, over esphome/micro-flac: every stream the device can
 * send decodes to its samples, bit for bit, and says how long it is.
 *
 * The decoder here is written from RFC 9639 apart from the library, for mono
 * 16-bit streams of a fixed block size: constant, verbatim, fixed and LPC
 * subframes, wasted bits, both residual codings and their escapes. It checks
 * both CRCs of every frame. ffmpeg judges the same encoder's streams in
 * interop.py when it is installed, and the VocaKey server's decoder the
 * fixture it made (web/tests/fixtures/flac/device.flac). */
#include <math.h>
#include <stdint.h>

#include "flac_upload.h"
#include "test_util.h"

/* ---------- A reader and a decoder ---------- */

typedef struct {
    const uint8_t *p;
    size_t len, bit; /* position in bits */
    int bad;
} rd_t;

static uint32_t get(rd_t *r, unsigned n)
{
    uint32_t v = 0;
    while (n--) {
        if (r->bit >= 8 * r->len) {
            r->bad = 1;
            return 0;
        }
        v = (v << 1) | ((r->p[r->bit >> 3] >> (7 - (r->bit & 7))) & 1);
        r->bit++;
    }
    return v;
}

static int32_t sget(rd_t *r, unsigned n)
{
    if (n == 0) return 0;
    const uint32_t v = get(r, n);
    return n == 32 ? (int32_t)v : (int32_t)(v << (32 - n)) >> (32 - n);
}

static uint8_t ref_crc8(const uint8_t *p, size_t n)
{
    uint8_t c = 0;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (uint8_t)(c & 0x80 ? (c << 1) ^ 0x07 : c << 1);
    }
    return c;
}

static uint16_t ref_crc16(const uint8_t *p, size_t n)
{
    uint16_t c = 0;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint16_t)(p[i] << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x8005 : c << 1);
    }
    return c;
}

/* What a decode found, besides the samples. */
typedef struct {
    uint32_t rate, total, min_block, max_block, frames;
    unsigned kinds[4]; /* subframes: constant, verbatim, fixed, LPC */
    unsigned wasted;   /* subframes with wasted bits */
} info_t;

/* The residual of a subframe (9.2.7) into y[order..n). */
static int residual(rd_t *r, int64_t *y, uint32_t n, unsigned order)
{
    const unsigned method = get(r, 2);
    if (method > 1) return -1;
    const unsigned pbits = method == 0 ? 4 : 5, escape = method == 0 ? 15 : 31;
    const unsigned po = get(r, 4);
    if ((n >> po) << po != n || (n >> po) < order) return -1;
    uint32_t i = order;
    for (uint32_t part = 0; part < (1u << po); part++) {
        const unsigned k = get(r, pbits);
        const uint32_t end = (part + 1) * (n >> po);
        if (k == escape) {
            const unsigned raw = get(r, 5);
            for (; i < end; i++) y[i] = sget(r, raw);
            continue;
        }
        for (; i < end; i++) {
            uint32_t q = 0;
            while (get(r, 1) == 0) {
                if (r->bad) return -1;
                q++;
            }
            const uint64_t u = ((uint64_t)q << k) | get(r, k);
            y[i] = (int64_t)(u >> 1) ^ -(int64_t)(u & 1);
        }
    }
    return r->bad ? -1 : 0;
}

/* Decodes `len` bytes into out[0..cap); returns the samples, or -1 for
 * anything that is not a valid mono 16-bit stream. */
static long decode(const uint8_t *p, size_t len, int16_t *out, size_t cap, info_t *info)
{
    memset(info, 0, sizeof(*info));
    rd_t r = {.p = p, .len = len};
    if (len < FLAC_UPLOAD_HEADER || memcmp(p, "fLaC", 4) != 0) return -1;
    r.bit = 32;
    if (get(&r, 1) != 1 || get(&r, 7) != 0 || get(&r, 24) != 34) return -1; /* the only block: STREAMINFO */
    info->min_block = get(&r, 16);
    info->max_block = get(&r, 16);
    get(&r, 24), get(&r, 24);
    info->rate = get(&r, 20);
    if (get(&r, 3) != 0 || get(&r, 5) != 15) return -1; /* mono, 16-bit */
    const uint32_t hi = get(&r, 4);
    info->total       = get(&r, 32);
    if (hi != 0) return -1;
    r.bit += 128; /* MD5 */

    static int64_t y[65536];
    size_t n_out = 0;
    while (r.bit < 8 * len) {
        const size_t start = r.bit / 8;
        if (get(&r, 16) != 0xFFF8) return -1; /* sync, fixed block size */
        const unsigned bs = get(&r, 4), rc = get(&r, 4);
        if (get(&r, 4) != 0) return -1;              /* mono */
        const unsigned ss = get(&r, 3);
        if ((ss != 0 && ss != 4) || get(&r, 1) != 0) return -1; /* 16-bit */
        /* frame number, UTF-8 */
        uint32_t num = get(&r, 8);
        if (num >= 0x80) {
            int extra = 0;
            while (num & (0x80 >> (extra + 1))) extra++;
            num &= 0x3F >> extra;
            for (int i = 0; i < extra; i++) {
                const uint32_t b = get(&r, 8);
                if ((b & 0xC0) != 0x80) return -1;
                num = (num << 6) | (b & 0x3F);
            }
        }
        if (num != info->frames) return -1;
        uint32_t n;
        if (bs == 1) n = 192;
        else if (bs >= 2 && bs <= 5) n = 576u << (bs - 2);
        else if (bs == 6) n = get(&r, 8) + 1;
        else if (bs == 7) n = get(&r, 16) + 1;
        else if (bs >= 8) n = 256u << (bs - 8);
        else return -1;
        if (rc == 12) get(&r, 8);
        else if (rc == 13 || rc == 14) get(&r, 16);
        else if (rc == 15) return -1;
        const uint8_t c8 = (uint8_t)get(&r, 8);
        if (r.bad || c8 != ref_crc8(p + start, r.bit / 8 - 1 - start)) return -1;
        if (n > info->max_block || n_out + n > cap) return -1;

        /* The subframe (9.2) */
        if (get(&r, 1) != 0) return -1;
        const unsigned type = get(&r, 6);
        unsigned wasted     = 0;
        if (get(&r, 1)) {
            wasted = 1;
            while (get(&r, 1) == 0 && !r.bad) wasted++;
            info->wasted++;
        }
        if (wasted >= 16) return -1;
        const unsigned bits = 16 - wasted;
        if (type == 0) {
            info->kinds[0]++;
            const int32_t v = sget(&r, bits);
            for (uint32_t i = 0; i < n; i++) y[i] = v;
        } else if (type == 1) {
            info->kinds[1]++;
            for (uint32_t i = 0; i < n; i++) y[i] = sget(&r, bits);
        } else if (type >= 8 && type <= 12) {
            info->kinds[2]++;
            const unsigned order = type - 8;
            if (order > n) return -1;
            for (unsigned i = 0; i < order; i++) y[i] = sget(&r, bits);
            if (residual(&r, y, n, order) != 0) return -1;
            for (uint32_t i = order; i < n; i++) {
                switch (order) {
                case 1: y[i] += y[i - 1]; break;
                case 2: y[i] += 2 * y[i - 1] - y[i - 2]; break;
                case 3: y[i] += 3 * y[i - 1] - 3 * y[i - 2] + y[i - 3]; break;
                case 4: y[i] += 4 * y[i - 1] - 6 * y[i - 2] + 4 * y[i - 3] - y[i - 4]; break;
                }
            }
        } else if (type >= 32) {
            info->kinds[3]++;
            const unsigned order = type - 31;
            if (order > n) return -1;
            for (unsigned i = 0; i < order; i++) y[i] = sget(&r, bits);
            const unsigned precision = get(&r, 4) + 1;
            const int shift          = sget(&r, 5);
            if (precision == 16 || shift < 0) return -1;
            int32_t coef[32];
            for (unsigned j = 0; j < order; j++) coef[j] = sget(&r, precision);
            if (residual(&r, y, n, order) != 0) return -1;
            for (uint32_t i = order; i < n; i++) {
                int64_t sum = 0;
                for (unsigned j = 0; j < order; j++) sum += (int64_t)coef[j] * y[i - 1 - j];
                y[i] += sum >> shift;
            }
        } else {
            return -1;
        }
        int16_t *x = out + n_out;
        for (uint32_t j = 0; j < n; j++) {
            const int64_t v = y[j] * (int64_t)(1u << wasted);
            if (v < -32768 || v > 32767) return -1;
            x[j] = (int16_t)v;
        }
        r.bit = (r.bit + 7) & ~(size_t)7;
        const uint16_t c16 = (uint16_t)get(&r, 16);
        if (r.bad || c16 != ref_crc16(p + start, r.bit / 8 - 2 - start)) return -1;
        n_out += n;
        info->frames++;
    }
    return (long)n_out;
}

/* ---------- Encoding, as the device does it ---------- */

static uint8_t s_state[8192];
static uint8_t s_frame[FLAC_UPLOAD_FRAME_CAP];

/* The whole stream into out; its length, or 0. Checks each frame against its
 * bound. */
static size_t encode(const int16_t *x, uint32_t n, uint32_t rate, uint8_t *out, size_t cap)
{
    if (flac_upload_state_size() > sizeof(s_state) || cap < FLAC_UPLOAD_HEADER ||
        !flac_upload_begin(s_state + 1 /* any alignment */, rate, n, out)) {
        return 0;
    }
    size_t pos = FLAC_UPLOAD_HEADER;
    for (;;) {
        const uint32_t left = flac_upload_left(s_state + 1);
        const size_t k      = flac_upload_frame(s_state + 1, x, s_frame, sizeof(s_frame));
        if (k == 0) {
            CHECK_EQ_INT(left, 0);
            break;
        }
        CHECK(k <= FLAC_UPLOAD_FRAME_CAP);
        if (pos + k > cap) return 0;
        memcpy(out + pos, s_frame, k);
        pos += k;
    }
    CHECK_EQ_INT(flac_upload_left(s_state + 1), 0);
    return pos;
}

static int16_t pcm[1200000], back[1200000];
static uint8_t flac[2600000];

/* Encodes x[0..n), decodes it, and holds the two to each other. */
static size_t round_trip(const char *what, uint32_t n, uint32_t rate, info_t *info)
{
    const size_t len = encode(pcm, n, rate, flac, sizeof(flac));
    CHECK(len > 0);
    const long got = decode(flac, len, back, sizeof(back) / sizeof(back[0]), info);
    if (got != (long)n || memcmp(pcm, back, n * sizeof(int16_t)) != 0) {
        tests_failed++;
        fprintf(stderr, "  FAIL %s: %ld samples back of %u, or different\n", what, got, n);
    }
    tests_run++;
    /* The header says how long the stream is, though it goes out first */
    CHECK_EQ_INT(info->total, n);
    CHECK_EQ_INT(info->rate, rate);
    CHECK_EQ_INT(info->max_block, FLAC_UPLOAD_BLOCK);
    return len;
}

static uint32_t s_seed = 12345;
static int32_t rnd(void)
{
    s_seed = s_seed * 1103515245u + 12345u;
    return (int32_t)(s_seed >> 8);
}

#define TWO_PI 6.283185307179586476925286766559

TEST_MAIN("flacup", {
    info_t info;
    uint8_t head[FLAC_UPLOAD_HEADER];

    /* Refused: too short, no state */
    CHECK(!flac_upload_begin(s_state, 16000, 15, head));
    CHECK(!flac_upload_begin(NULL, 16000, 1000, head));
    CHECK(flac_upload_begin(s_state, 16000, 16, head));

    /* The header, field by field: 16 kHz, mono, 16-bit, 20000 samples */
    CHECK(flac_upload_begin(s_state, 16000, 20000, head));
    CHECK(memcmp(head, "fLaC", 4) == 0);
    CHECK(head[4] == 0x80 && head[7] == 34);                          /* the last block, STREAMINFO */
    CHECK(head[18] == 0x03 && head[19] == 0xE8 && head[20] == 0x00); /* 16000 << 4: rate, then channels - 1 = 0 */
    CHECK(head[21] == 0xF0);                                          /* bits - 1 = 15, top of the count = 0 */
    CHECK(head[22] == 0x00 && head[23] == 0x00 && head[24] == 0x4E && head[25] == 0x20); /* 20000 */

    /* A frame's room is checked first */
    CHECK_EQ_INT(flac_upload_frame(s_state, pcm, s_frame, FLAC_UPLOAD_FRAME_CAP - 1), 0);
    CHECK_EQ_INT(flac_upload_left(s_state), 20000);

    /* Silence: a few bytes a frame */
    memset(pcm, 0, sizeof(pcm));
    size_t len = round_trip("silence", 3 * 4096, 16000, &info);
    CHECK(len < 100);

    /* A tone: a fraction of the bytes */
    for (uint32_t i = 0; i < 16000; i++) pcm[i] = (int16_t)(12000.0 * sin(TWO_PI * 440.0 * i / 16000));
    len = round_trip("tone", 16000, 16000, &info);
    CHECK(len < 16000 * 2 * 2 / 5);
    CHECK_EQ_INT(info.kinds[1], 0);

    /* Full-scale noise: never much bigger than the samples */
    for (uint32_t i = 0; i < 40000; i++) pcm[i] = (int16_t)rnd();
    len = round_trip("noise", 40000, 16000, &info);
    CHECK(len <= FLAC_UPLOAD_HEADER + 2 * 40000 + 10 * 32);

    /* The worst residuals there are: full scale, every sign flip */
    for (uint32_t i = 0; i < 9000; i++) pcm[i] = (i & 1) ? 32767 : -32768;
    round_trip("square", 9000, 16000, &info);
    for (uint32_t i = 0; i < 9000; i++) pcm[i] = (i % 3) ? -32768 : 32767;
    round_trip("square 3", 9000, 16000, &info);

    /* Samples that all end in zeros: wasted bits */
    for (uint32_t i = 0; i < 9000; i++) pcm[i] = (int16_t)((rnd() & 0xFF0) - 0x800);
    round_trip("wasted", 9000, 16000, &info);
    CHECK(info.wasted > 0);

    /* Noise at the level of a quiet room: Rice codes with small parameters */
    for (uint32_t i = 0; i < 50000; i++) pcm[i] = (int16_t)((rnd() & 15) - 7);
    len = round_trip("hiss", 50000, 16000, &info);
    CHECK(len < 50000 * 2 / 3);

    /* Every length about a block's edge, and short streams; the last frame of
     * 1 to 4 samples */
    for (uint32_t i = 0; i < 20000; i++) pcm[i] = (int16_t)(8000.0 * sin(TWO_PI * 300.0 * i / 16000) + (rnd() & 255));
    const uint32_t lengths[] = {16, 17, 100, 4095, 4096, 4097, 4098, 4099, 4100, 4101, 8192, 8193, 3 * 4096 + 5, 12345};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        char what[32];
        snprintf(what, sizeof(what), "length %u", (unsigned)lengths[i]);
        round_trip(what, lengths[i], 16000, &info);
        CHECK_EQ_INT(info.frames, (lengths[i] + 4095) / 4096);
    }

    /* Other rates: FLAC's own codes, and one the frame header spells out */
    round_trip("8 kHz", 20000, 8000, &info);
    round_trip("44.1 kHz", 20000, 44100, &info);
    round_trip("11025 Hz", 20000, 11025, &info);

    /* The longest clip and more (75 s): frame numbers past 127 take two
     * bytes; speech-like, so that LPC has something to predict */
    for (uint32_t i = 0; i < 1200000; i++) {
        pcm[i] = (int16_t)(6000.0 * sin(TWO_PI * 200.0 * i / 16000) * sin(TWO_PI * 0.5 * i / 16000) +
                           2000.0 * sin(TWO_PI * 1300.0 * i / 16000) + (rnd() & 63) - 31);
    }
    len = round_trip("long", 1200000, 16000, &info);
    CHECK_EQ_INT(info.frames, (1200000 + 4095) / 4096);
    CHECK(len < 1200000 * 2 * 3 / 4);

    /* Encoding a stream twice gives the same bytes */
    static uint8_t again[sizeof(flac)];
    CHECK_EQ_INT(encode(pcm, 1200000, 16000, again, sizeof(again)), len);
    CHECK(memcmp(flac, again, len) == 0);
})
