/* The website's picture of the level stage (web/src/lib/components/NoiseCallout.svelte): a made-up dictation, run
 * through the firmware's own audio code and cut into columns of peaks for the page to draw.
 *
 * Nothing here is a recording of anyone. The dictation is synthetic and seeded: "pick up bread on the way back" as
 * voiced syllables (pulses through formants), spoken close enough that the p and the b's pop, with the press tone
 * before it, the BOOT button's click and the release tone after it, on a quiet room's hiss. It is then kept and
 * levelled as main/audio_capture.c does it: core/tonegate.c picks the samples a clip keeps, 5 ms chunk by chunk, and
 * core/cleanup.c high-passes them as they arrive and levels the clip at the release. Each stage's peaks go to
 * voiceClip.ts. From the repository root:
 *
 *   cc -std=c11 -O1 -Icomponents/core/include -o /tmp/voice-clip web/scripts/voice-clip.c \
 *       components/core/tonegate.c components/core/cleanup.c -lm
 *   /tmp/voice-clip > web/src/lib/components/voiceClip.ts
 *
 * It prints what cleanup.c reported on stderr. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "core/cleanup.h"
#include "core/tonegate.h"

#define RATE    16000
#define PI      3.14159265358979
#define CHUNK   80    /* one I2S DMA buffer, 5 ms (BOARD_AUDIO_DMA_FRAMES) */
#define N       36800 /* the picture, 2.3 s: from the press to just after the release tone */
#define COLUMNS 720   /* peaks per stage; the page merges them down to its own bar count */

/* The device's timings (main/beeper.c, board.h, hw_button.c) and the press's */
#define PRESS_TONE_S   0.034 /* BEEP_PRESS_MS, heard from 11 ms after it is asked for */
#define RELEASE_TONE_S 0.040
#define RING_US        70000
#define BUFFER_US      5000 /* BOARD_AUDIO_DMA_US */
#define CLICK_CUT_US   60000 /* RELEASE_CLICK_US */
#define RELEASE_US     2200000

/* The voice: the stressed word's peak, the other words' against it, and the loudest pop (full scale 1). Chosen so that
 * the level stage picks about +12 dB and its limiter takes about 1 dB off the stressed word, like the board's
 * dictations (DSP_REPORT.md section 9: 1.4 dB at most), and the high-pass takes 15 % of the clip's energy (section 1:
 * 2-17 % below 100 Hz). */
#define VOICE  0.25
#define REST   0.70
#define POP    0.072
#define STRESS 1.5

static double pcm[N]; /* what the microphone hears, full scale 1 */

/* xorshift: the same dictation every run */
static uint32_t seed = 0x5eed1234u;
static double rnd(void)
{
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return (seed >> 8) / 16777216.0;
}
static double gauss(void) { return sqrt(-2.0 * log(rnd() + 1e-12)) * cos(2.0 * PI * rnd()); }

static size_t at(double s) { return (size_t)(s * RATE); }

/* A tone as the beeper renders it: a sine under a Hann window */
static void tone(double from, double secs, double hz, double peak)
{
    const size_t n = at(secs), s0 = at(from);
    for (size_t i = 0; i < n && s0 + i < N; i++) {
        pcm[s0 + i] += peak * sin(2.0 * PI * hz * i / RATE) * 0.5 * (1.0 - cos(2.0 * PI * i / (n - 1)));
    }
}

/* A two-pole resonance at hz, bw wide: one formant of the vocal tract */
typedef struct {
    double a1, a2, g, y1, y2;
} formant_t;
static formant_t formant(double hz, double bw)
{
    const double r = exp(-PI * bw / RATE), th = 2.0 * PI * hz / RATE;
    return (formant_t){.a1 = -2.0 * r * cos(th), .a2 = r * r, .g = 1.0 - r};
}
static double ring(formant_t *f, double x)
{
    const double y = f->g * x - f->a1 * f->y1 - f->a2 * f->y2;
    f->y2 = f->y1, f->y1 = y;
    return y;
}

/* A voiced syllable: a pulse each pitch period, rung through three formants, under a swell; a stressed one swells
 * more, early, at its vowel. Its loudest sample is `peak`. */
static void syllable(double from, double secs, double peak, double f0a, double f0b, double f1, double f2,
                     double stress)
{
    static double buf[RATE];
    const size_t n = at(secs), s0 = at(from);
    formant_t r1 = formant(f1, 90), r2 = formant(f2, 130), r3 = formant(2600, 200);
    const double wobble = 2.0 * PI * rnd(), rate = 4.0 + 3.0 * rnd();
    double next = 0.0, held = 0.0, norm = 0.0;
    for (size_t i = 0; i < n; i++) {
        const double k = (double)i / n, t = (double)i / RATE, left = (double)(n - i) / RATE;
        /* The pulses a little uneven, as a real voice's are, and differentiated (the lips do that), so there is no
         * DC in them for the high-pass to take */
        double x = -held;
        held     = 0.0;
        if (t >= next) {
            held = 1.0 + 0.08 * gauss();
            x += held;
            next += (1.0 + 0.01 * gauss()) / (f0a + (f0b - f0a) * k);
        }
        const double v = ring(&r1, x) + 0.5 * ring(&r2, x) - 0.3 * ring(&r3, x);
        double env     = fmin(1.0, t / 0.025) * fmin(1.0, left / 0.07); /* in over 25 ms, out over 70 */
        env            = env * env * (3.0 - 2.0 * env);
        env *= (0.75 + 0.25 * sin(2.0 * PI * rate * t + wobble)) * (1.0 + stress * exp(-pow((k - 0.3) / 0.12, 2)));
        buf[i] = v * env;
        norm   = fmax(norm, fabs(buf[i]));
    }
    for (size_t i = 0; i < n && s0 + i < N; i++) {
        pcm[s0 + i] += peak * buf[i] / norm;
    }
}

/* A burst of noise, dying away: a consonant's release, or the button's click */
static void burst(double from, double secs, double peak, double bright)
{
    const size_t n = at(secs), s0 = at(from);
    double lp = 0.0;
    for (size_t i = 0; i < n && s0 + i < N; i++) {
        const double x = gauss();
        lp += (x - lp) * (1.0 - bright);
        pcm[s0 + i] += peak * (x - lp) * exp(-4.0 * (double)i / n) * 0.4;
    }
}

/* A plosive's pop: the breath of a p or a b hitting the microphone, a push and a smaller pull back */
static void pop(double from, double secs, double peak)
{
    const size_t n = at(secs), s0 = at(from);
    for (size_t i = 0; i < n && s0 + i < N; i++) {
        const double k = (double)i / n;
        pcm[s0 + i] += peak * (k < 0.4 ? sin(PI * k / 0.4) : -0.35 * sin(PI * (k - 0.4) / 0.6));
    }
}

static void dictation(void)
{
    /* The room: hiss at about -67 dBFS, where the board's floor sits at 12 dB of codec gain */
    for (size_t i = 0; i < N; i++) {
        pcm[i] = 0.00045 * gauss();
    }
    /* The press tone, and its echo off the walls, 50 dB down */
    tone(0.011, PRESS_TONE_S, 1320.0, 0.20);
    tone(0.055, 0.045, 1320.0, 0.20 * 0.003);

    /* Start, length, peak, pitch from and to, two formants, stress */
    const double w = VOICE * REST;
    pop(0.284, 0.036, POP * 0.8);
    syllable(0.300, 0.17, w * 0.40, 150, 165, 400, 2000, 0); /* pick */
    burst(0.470, 0.030, w * 0.15, 0.92);
    syllable(0.525, 0.13, w * 0.30, 160, 140, 650, 1200, 0); /* up */
    pop(0.760, 0.040, POP);
    syllable(0.785, 0.25, w * 0.50, 145, 125, 600, 1800, 0); /* bread */
    syllable(1.220, 0.14, w * 0.26, 140, 150, 600, 900, 0);  /* on */
    syllable(1.380, 0.10, w * 0.20, 150, 140, 450, 1500, 0); /* the */
    syllable(1.500, 0.24, VOICE, 175, 140, 650, 1700, STRESS); /* way */
    pop(1.775, 0.034, POP * 0.67);
    syllable(1.795, 0.21, w * 0.45, 135, 115, 700, 1600, 0); /* back */
    burst(2.000, 0.035, w * 0.18, 0.92);

    /* Let go: the contacts click 28 ms before the release counts, then the release tone */
    burst(2.172, 0.005, 0.30, 0.3);
    tone(2.211, RELEASE_TONE_S, 880.0, 0.20);
}

/* The microphone's samples; the clip as the device keeps it, high-passed, then levelled; where each clip sample sits
 * in the picture */
static int16_t mic[N], hp[N], clip[N];
static size_t where[N];
static float scratch[2 * (N / 320 + 1)], recent[CLEANUP_RECENT];

/* One stage's peaks: the lowest and highest sample in each column */
static void columns(const int16_t *s, const size_t *idx, size_t n, float *lo, float *hi)
{
    for (int c = 0; c < COLUMNS; c++) {
        lo[c] = hi[c] = 0.0f;
    }
    for (size_t k = 0; k < n; k++) {
        const int c   = (int)((idx ? idx[k] : k) * COLUMNS / N);
        const float v = s[k] / 32768.0f;
        lo[c] = fminf(lo[c], v), hi[c] = fmaxf(hi[c], v);
    }
}

/* One stage, interleaved, as base64: each peak companded to a byte, sign * sqrt(|v|) * 127, so the quiet recording
 * keeps its detail */
static void emit(const char *name, const float *lo, const float *hi)
{
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t b[2 * COLUMNS];
    for (int c = 0; c < 2 * COLUMNS; c++) {
        const float v = c % 2 ? hi[c / 2] : lo[c / 2];
        b[c]          = (uint8_t)(int8_t)lroundf(copysignf(sqrtf(fminf(1.0f, fabsf(v))), v) * 127.0f);
    }
    printf("export const %s =\n\t'", name);
    for (int i = 0; i < 2 * COLUMNS; i += 3) {
        const uint32_t x = (uint32_t)b[i] << 16 | (uint32_t)b[i + 1] << 8 | b[i + 2];
        printf("%c%c%c%c%s", b64[x >> 18 & 63], b64[x >> 12 & 63], b64[x >> 6 & 63], b64[x & 63],
               i / 3 % 27 == 26 && i + 3 < 2 * COLUMNS ? "' +\n\t'" : "");
    }
    printf("';\n");
}

int main(void)
{
    _Static_assert(2 * COLUMNS % 3 == 0, "base64 without padding");
    dictation();
    for (size_t i = 0; i < N; i++) {
        const double v = round(pcm[i] * 32768.0);
        mic[i]         = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }

    /* The speaker's window (beeper.c): the press tone asked for at 0, handed to I2S 0.2 ms later */
    tonegate_window_t win = {0};
    tonegate_asked(&win, 0);
    tonegate_played(&win, 200, (int64_t)(PRESS_TONE_S * 1e6), BUFFER_US, RING_US);

    /* The recorder (audio_capture.c): begun 1 ms after the press, fed a chunk as I2S finishes each. At the release
     * (talk_stop()) BOOT cuts the last 60 ms and the release tone is asked for; the state machine ends the recording
     * 2 ms later. */
    tonegate_t gate = {.open_us = 1000, .close_us = TONEGATE_NEVER};
    cleanup_stream_t level;
    if (!cleanup_stream_begin(&level, RATE, &CLEANUP_DEFAULTS, scratch, N, recent)) {
        return 1;
    }
    size_t kept          = 0;
    int64_t last_kept_us = 0;
    for (size_t c0 = 0; c0 + CHUNK <= N; c0 += CHUNK) {
        const int64_t last_us = (int64_t)(c0 + CHUNK - 1) * 1000000 / RATE;
        if (last_us >= RELEASE_US + 2000) {
            break;
        }
        if (last_us >= RELEASE_US && gate.close_us == TONEGATE_NEVER) {
            gate.close_us = RELEASE_US - CLICK_CUT_US;
            tonegate_asked(&win, RELEASE_US);
        }
        gate.mute_from_us  = win.from_us;
        gate.mute_until_us = win.until_us;
        int16_t out[CHUNK], slot[CHUNK];
        int64_t last;
        const size_t k = tonegate_keep(&gate, mic + c0, CHUNK, last_us, 1000000000u / RATE, out, &last);
        /* Which ones: the same gate, on the chunk's sample numbers */
        for (int j = 0; j < CHUNK; j++) {
            slot[j] = (int16_t)j;
        }
        (void)tonegate_keep(&gate, slot, CHUNK, last_us, 1000000000u / RATE, slot, NULL);
        if (k == 0) {
            continue;
        }
        for (size_t j = 0; j < k; j++) {
            where[kept + j] = c0 + (size_t)slot[j];
        }
        cleanup_stream_feed(&level, out, k);
        memcpy(clip + kept, out, k * sizeof(int16_t));
        kept += k, last_kept_us = last;
    }
    /* audio_record_end(): what was kept from the cut on comes off the end (kept_bytes()) */
    const size_t n = kept - ((size_t)((last_kept_us - (RELEASE_US - CLICK_CUT_US)) * RATE / 1000000) + 1);
    memcpy(hp, clip, n * sizeof(int16_t));
    cleanup_report_t r;
    if (!cleanup_stream_finish(&level, clip, n, &r)) {
        return 1;
    }

    static float lo[3][COLUMNS], hi[3][COLUMNS];
    columns(mic, NULL, N, lo[0], hi[0]);
    columns(hp, where, n, lo[1], hi[1]);
    columns(clip, where, n, lo[2], hi[2]);

    printf("// Generated by web/scripts/voice-clip.c, which says how: a synthetic dictation (no one's voice) run\n"
           "// through the firmware's own core/tonegate.c and core/cleanup.c. Do not edit.\n\n");
    printf("/** Columns of peaks across the picture, and its length (s): from the press to after the release tone */\n");
    printf("export const COLUMNS = %d;\nexport const LENGTH = %.2f;\n", COLUMNS, (double)N / RATE);
    printf("/** The clip the device keeps (s): from when the press tone has died away to 60 ms before the release */\n");
    printf("export const CLIP = [%.4f, %.4f] as const;\n", where[0] / (double)RATE, (where[n - 1] + 1) / (double)RATE);
    printf("/** The device's own sounds as the microphone heard them (s): the press tone, BOOT's click, the release "
           "tone */\n");
    printf("export const OWN = [\n\t[0.011, %.3f],\n\t[2.172, 2.177],\n\t[2.211, %.3f]\n] as const;\n",
           0.011 + PRESS_TONE_S, 2.211 + RELEASE_TONE_S);
    printf("/** What cleanup.c reported on the clip */\n");
    printf("export const REPORT = {\n\tspeechDbfs: %.1f,\n\tnoiseDbfs: %.1f,\n\tgainDb: %.2f,\n\tlimited: %u,\n"
           "\tmaxReductionDb: %.2f\n} as const;\n",
           r.speech_dbfs, r.noise_dbfs, r.gain_db, (unsigned)r.limited, r.max_reduction_db);
    printf("/** CLEANUP_DEFAULTS */\n");
    printf("export const TARGET_DBFS = %.0f;\nexport const CEILING_DBFS = %.0f;\nexport const HIGHPASS_HZ = %.0f;\n\n",
           CLEANUP_DEFAULTS.target_dbfs, CLEANUP_DEFAULTS.ceiling_dbfs, CLEANUP_DEFAULTS.highpass_hz);
    printf("/** Each stage's lowest and highest sample in each column, interleaved; byte b is sign(b) (b / 127)^2 */\n");
    emit("RECORDED", lo[0], hi[0]);
    emit("HIGH_PASSED", lo[1], hi[1]);
    emit("SENT", lo[2], hi[2]);

    double in = 0.0, out = 0.0;
    for (size_t k = 0; k < n; k++) {
        in += (double)mic[where[k]] * mic[where[k]];
        out += (double)hp[k] * hp[k];
    }
    fprintf(stderr, "clip %.3f-%.3f s: speech %.1f dBFS, floor %.1f, gain %+.2f dB, limiter on %u samples by %.2f dB;"
                    " the high-pass took %.1f %% of its energy\n",
            where[0] / (double)RATE, (where[n - 1] + 1) / (double)RATE, r.speech_dbfs, r.noise_dbfs, r.gain_db,
            (unsigned)r.limited, r.max_reduction_db, 100.0 * (1.0 - out / in));
    return 0;
}
