/* The level stage frozen as it was at 30eeb1f, before the performance work
 * (PERF_REPORT.md, L6): the oracle test_cleanup_equiv holds cleanup_run()
 * to, byte for byte. NEVER EDIT what follows the defines: it is a verbatim
 * copy of components/core/cleanup.c at that commit, and an oracle that is
 * changed along with what it checks checks nothing. The defines give its
 * symbols names of their own so that it links beside the real one. */
#define cleanup_run      cleanup_run_ref
#define cleanup_frames   cleanup_frames_ref
#define CLEANUP_DEFAULTS CLEANUP_DEFAULTS_REF

#include "core/cleanup.h"

#include <math.h>
#include <stdlib.h>

const cleanup_params_t CLEANUP_DEFAULTS = {
    .target_dbfs  = -24.0f,
    .max_gain_db  = 40.0f,
    .ceiling_dbfs = -1.0f,
    .highpass_hz  = 100.0f,
};

#define FULL_SCALE 32768.0f
#define PI_F       3.14159265f /* M_PI is not C11: glibc hides it under -std=c11 */
/* The first and last 100 ms are left out of the level: whatever is left of
 * the tones and the button's click lives there. */
#define GUARD_FRAMES 5
#define LOOKAHEAD_MS 2
#define RELEASE_MS   60
/* In over 50 ms, out over 5. The room keeps sending the press tone back for
 * a while after the recorder starts, about 50 dB down but -45 dBFS once
 * levelled, and how long depends on the room: a reviewer measured 1320 Hz
 * still 10 dB up in the first 20 ms of silent clips. A 50 ms raised cosine
 * takes 23 dB off the first 10 ms and 12 dB at 20 ms, long before anyone's
 * first word. The end only needs to not click. */
#define FADE_IN_MS   50
#define FADE_OUT_MS  5
#define RING         64 /* a power of two above the look-ahead in samples: 32 at 16 kHz; on the caller's stack */

typedef struct {
    float b0, b1, b2, a1, a2; /* normalised: a0 == 1 */
    float z1, z2;
} biquad_t;

/* RBJ high-pass, Butterworth Q. With fc 0 it passes everything. */
static biquad_t highpass(float fc, uint32_t rate)
{
    if (fc <= 0.0f) {
        return (biquad_t){.b0 = 1.0f};
    }
    const float w0 = 2.0f * PI_F * fc / (float)rate;
    const float c = cosf(w0), alpha = sinf(w0) / (2.0f * 0.70710678f);
    const float a0 = 1.0f + alpha;
    return (biquad_t){
        .b0 = (1.0f + c) / 2.0f / a0,
        .b1 = -(1.0f + c) / a0,
        .b2 = (1.0f + c) / 2.0f / a0,
        .a1 = -2.0f * c / a0,
        .a2 = (1.0f - alpha) / a0,
    };
}

static inline float step(biquad_t *q, float x) /* transposed direct form II */
{
    const float y = q->b0 * x + q->z1;
    q->z1         = q->b1 * x - q->a1 * y + q->z2;
    q->z2         = q->b2 * x - q->a2 * y;
    return y;
}

static float level_dbfs(float mean_square)
{
    return 10.0f * log10f(fmaxf(mean_square, 1e-3f) / (FULL_SCALE * FULL_SCALE));
}

static int by_value(const void *a, const void *b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

/* Linear interpolation between the closest ranks, as numpy does by default. */
static float percentile(const float *sorted, size_t n, float p)
{
    const float k = (float)(n - 1) * p;
    const size_t lo = (size_t)k;
    const size_t hi = lo + 1 < n ? lo + 1 : lo;
    return sorted[lo] + (sorted[hi] - sorted[lo]) * (k - (float)lo);
}

/* Rounded to the nearest, without roundf(): a library call on every sample. */
static inline int16_t to_pcm(float v)
{
    if (v >= 32767.0f) {
        return 32767;
    }
    if (v <= -32768.0f) {
        return -32768;
    }
    return (int16_t)(v < 0.0f ? v - 0.5f : v + 0.5f);
}

size_t cleanup_frames(size_t n, uint32_t rate)
{
    const size_t frame = (size_t)rate * CLEANUP_FRAME_MS / 1000;
    return frame ? n / frame : 0;
}

/* Steps 1 and 2: high-pass the clip in place, and measure its speech level
 * from the frames. Rounding the filtered samples back to 16 bits costs
 * nothing audible: at the gain the board records with, the room's noise is
 * several LSB, and the rounding is a third of one.
 *
 * The loops over samples call nothing. A call in them (cosf, fminf, a float
 * division, which the S3 does in software) makes the compiler save and
 * restore every float register it holds around it, and it put that on every
 * sample: the first version spent 4/5 of its time doing so. */
static void measure(int16_t *pcm, size_t n, uint32_t rate, const cleanup_params_t *p, float *scratch,
                    cleanup_report_t *r, float *largest)
{
    const size_t frame  = (size_t)rate * CLEANUP_FRAME_MS / 1000;
    const size_t frames = cleanup_frames(n, rate);
    float *energy = scratch, *sorted = scratch + frames;
    const float per_frame = 1.0f / (float)(frame ? frame : 1);

    biquad_t q = highpass(p->highpass_hz, rate);
    size_t i   = 0;
    float most = 0.0f;
    for (size_t f = 0; f < frames; f++) {
        float sum = 0.0f;
        for (const size_t end = i + frame; i < end; i++) {
            const float y = step(&q, (float)pcm[i]);
            pcm[i]        = to_pcm(y);
            sum += y * y;
            most = fabsf(y) > most ? fabsf(y) : most;
        }
        energy[f] = sum * per_frame;
    }
    for (; i < n; i++) { /* the part of a frame at the end */
        const float y = step(&q, (float)pcm[i]);
        pcm[i]        = to_pcm(y);
        most          = fabsf(y) > most ? fabsf(y) : most;
    }
    *largest = most + 1.0f; /* after rounding */

    /* The top leaves the edges out once the clip is long enough to spare
     * them: what is left of a tone or a click is loud and lives there. The
     * floor does not: the quiet before the first word and after the last is
     * exactly where it is, and a one-word clip has little else. Taken from
     * the middle alone, a short "yes" had its floor in the word itself, and
     * passed for not speech. */
    const size_t guard = frames >= 4 * GUARD_FRAMES + 10 ? GUARD_FRAMES : 0;
    const size_t first = guard, count = frames - 2 * guard;
    r->speech_dbfs = -120.0f;
    r->noise_dbfs  = -120.0f;
    if (count == 0) {
        return;
    }
    for (size_t f = 0; f < count; f++) {
        sorted[f] = level_dbfs(energy[first + f]);
    }
    qsort(sorted, count, sizeof(float), by_value);
    const float top = percentile(sorted, count, 0.95f);
    for (size_t f = 0; f < frames; f++) {
        sorted[f] = level_dbfs(energy[f]);
    }
    qsort(sorted, frames, sizeof(float), by_value);
    const float noise = percentile(sorted, frames, 0.10f);
    r->noise_dbfs     = noise;
    if (top - noise < 10.0f || top < -72.0f) {
        return; /* nothing stands out from the floor: not speech */
    }

    /* The power mean of the frames clearly above the floor, each capped at
     * the top, so a click or a clap in one frame cannot drag the level up. */
    const float threshold = fmaxf(noise + 8.0f, top - 25.0f);
    const float cap       = FULL_SCALE * FULL_SCALE * powf(10.0f, top / 10.0f);
    float sum             = 0.0f;
    size_t active         = 0;
    for (size_t f = first; f < first + count; f++) {
        if (level_dbfs(energy[f]) >= threshold) {
            sum += fminf(energy[f], cap);
            active++;
        }
    }
    if (active > 0) {
        r->speech      = true;
        r->speech_dbfs = level_dbfs(sum / (float)active);
    }
}

bool cleanup_run(int16_t *pcm, size_t n, uint32_t rate, const cleanup_params_t *p, float *scratch,
                 cleanup_report_t *r)
{
    const size_t lookahead = (size_t)rate * LOOKAHEAD_MS / 1000;
    if (pcm == NULL || n == 0 || rate == 0 || p == NULL || r == NULL || lookahead + 1 >= RING ||
        (cleanup_frames(n, rate) > 0 && scratch == NULL)) {
        return false;
    }
    /* At or past half the rate the filter is unstable, and a limiter whose
     * ceiling the gain puts below one LSB limits everything to nothing. */
    if (!(p->highpass_hz >= 0.0f && p->highpass_hz < (float)rate / 2.0f) || !(p->max_gain_db >= 0.0f) ||
        !(p->ceiling_dbfs <= 0.0f) || p->ceiling_dbfs - p->max_gain_db < -90.0f) {
        return false;
    }
    *r = (cleanup_report_t){0};
    float largest;
    measure(pcm, n, rate, p, scratch, r, &largest);

    if (r->speech) {
        r->gain_db = fminf(fmaxf(p->target_dbfs - r->speech_dbfs, 0.0f), p->max_gain_db);
    }

    /* Pass 2: the gain, and a limiter with a look-ahead: a sample's gain
     * already falls for a peak up to LOOKAHEAD_MS later, so the peak itself
     * never goes over. The gain is the same for every sample, so the peaks
     * can be found before it, in the 16-bit samples: the largest magnitude in
     * the look-ahead window is kept in a monotonic queue, indices whose
     * magnitudes decrease. Reads run `lookahead` samples ahead of the
     * writes, so it works in place. */
    const float gain    = powf(10.0f, r->gain_db / 20.0f);
    const float ceiling = FULL_SCALE * powf(10.0f, p->ceiling_dbfs / 20.0f);
    const float release = expf(-1.0f / ((float)rate * RELEASE_MS / 1000.0f));
    /* Over the ceiling once multiplied by the gain. ceiling / (peak * gain)
     * is then (limit / peak) and done as an integer division, in Q16: the S3
     * divides integers in hardware and floats in a library call. */
    const float limit_f = ceiling / gain;
    const int32_t limit = limit_f >= 32768.0f ? 32768 : (int32_t)limit_f;
    const uint32_t limit_q16 = (uint32_t)limit << 16;

    uint16_t magnitude[RING]; /* |sample|, 0..32768 */
    uint32_t queue[RING];
    uint32_t head = 0, tail = 0;
    size_t next   = 0;
    float current = 1.0f, lowest = 1.0f;
    uint32_t limited = 0;

    /* Nearly always, nothing would reach the ceiling: then the gain is a
     * plain multiply (or nothing at all), and the limiter's ~100
     * instructions a sample are only spent on a clip that needs them. */
    const bool needs_limiter = largest * gain > ceiling;
    if (!needs_limiter && gain != 1.0f) {
        for (size_t i = 0; i < n; i++) {
            pcm[i] = to_pcm((float)pcm[i] * gain);
        }
    }
    for (size_t i = 0; needs_limiter && i < n; i++) {
        for (; next < n && next <= i + lookahead; next++) {
            const uint16_t m = (uint16_t)(pcm[next] < 0 ? -(int32_t)pcm[next] : pcm[next]);
            magnitude[next % RING] = m;
            while (tail != head && magnitude[queue[(tail - 1) % RING] % RING] <= m) {
                tail--;
            }
            queue[tail++ % RING] = (uint32_t)next;
        }
        while (queue[head % RING] < i) {
            head++;
        }

        const int32_t peak = magnitude[queue[head % RING] % RING];
        const float want   = peak > limit ? (float)(limit_q16 / (uint32_t)peak) * (1.0f / 65536.0f) : 1.0f;
        current            = want < current ? want : 1.0f - (1.0f - current) * release;
        if (current > want) {
            current = want;
        }
        if (current < 0.999f) {
            limited++;
            lowest = current < lowest ? current : lowest;
        }
        pcm[i] = to_pcm((float)pcm[i] * gain * current);
    }
    r->limited = limited;

    /* Raised-cosine fades: a clip cut out of a recording starts and stops
     * mid-waveform, and a step is a click. Each at most half the clip. */
    const size_t in  = (size_t)rate * FADE_IN_MS / 1000 < n / 2 ? (size_t)rate * FADE_IN_MS / 1000 : n / 2;
    const size_t out = (size_t)rate * FADE_OUT_MS / 1000 < n / 2 ? (size_t)rate * FADE_OUT_MS / 1000 : n / 2;
    for (size_t i = 0; i < in; i++) {
        pcm[i] = to_pcm((float)pcm[i] * 0.5f * (1.0f - cosf(PI_F * (float)i / (float)in)));
    }
    for (size_t i = 0; i < out; i++) {
        pcm[n - 1 - i] = to_pcm((float)pcm[n - 1 - i] * 0.5f * (1.0f - cosf(PI_F * (float)i / (float)out)));
    }
    r->max_reduction_db = lowest < 1.0f ? -20.0f * log10f(lowest) : 0.0f; /* not -0.0 */
    return true;
}
