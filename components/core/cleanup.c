#include "core/cleanup.h"

#include <math.h>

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
#define SCAN         1024 /* how far past a window the limiter's scan reads at a time: still cached when written */

typedef cleanup_biquad_t biquad_t;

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

static float median3(float x, float y, float z)
{
    return x < y ? (y < z ? y : (x < z ? z : x)) : (x < z ? x : (y < z ? z : y));
}

/* Puts in a[k] (k < n) the value a sort would put there, nothing larger
 * before it and nothing smaller after it, in linear time on average. Each
 * round splits the range three ways (below, equal to, above) around the
 * median of three values taken at pseudo-random places: first, middle and
 * last would go quadratic on levels that rise and then fall, as one long
 * sound's do. */
static void select_rank(float *a, size_t n, size_t k)
{
    uint32_t seed = 1;
    size_t lo = 0, hi = n; /* a[k]'s value is somewhere in a[lo..hi) */
    while (hi - lo > 1) {
        float pick[3];
        for (int s = 0; s < 3; s++) {
            seed    = seed * 1664525u + 1013904223u;
            pick[s] = a[lo + (seed >> 8) % (hi - lo)];
        }
        const float pivot = median3(pick[0], pick[1], pick[2]);
        size_t below = lo, i = lo, above = hi; /* [lo, below) <, [below, i) ==, [above, hi) > the pivot */
        while (i < above) {
            const float v = a[i];
            if (v < pivot) {
                a[i]       = a[below];
                a[below++] = v;
                i++;
            } else if (v > pivot) {
                a[i]       = a[--above];
                a[above]   = v;
            } else {
                i++;
            }
        }
        if (k < below) {
            hi = below;
        } else if (k >= above) {
            lo = above;
        } else {
            return; /* a[k] is the pivot */
        }
    }
}

/* Linear interpolation between the closest ranks, as numpy does by default:
 * word for word what the level stage did when it sorted the levels, and in a
 * function of its own. A compiler may fuse a multiply into the add or
 * subtract that uses it (the S3's FPU has a fused multiply-add), and whether
 * it does can depend on what else is in the block: with the selection's
 * loops between k and its use, the host's compiler stopped fusing
 * (n - 1) * p into k - lo, which it did in the sorted version, and the top
 * moved by one ulp. */
__attribute__((noinline)) static float interpolate(const float *ranked, size_t n, float p)
{
    const float k = (float)(n - 1) * p;
    const size_t lo = (size_t)k;
    const size_t hi = lo + 1 < n ? lo + 1 : lo;
    return ranked[lo] + (ranked[hi] - ranked[lo]) * (k - (float)lo);
}

/* The percentile without sorting: the two ranks interpolate() reads are
 * selected into place. Reorders a. */
static float percentile(float *a, size_t n, float p)
{
    const size_t lo = (size_t)((float)(n - 1) * p);
    select_rank(a, n, lo);
    if (lo + 1 < n) { /* the next rank up: the smallest of what select_rank() left after a[lo] */
        size_t at = lo + 1;
        for (size_t i = lo + 2; i < n; i++) {
            at = a[i] < a[at] ? i : at;
        }
        const float v = a[at];
        a[at]         = a[lo + 1];
        a[lo + 1]     = v;
    }
    return interpolate(a, n, p);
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

/* Step 1, and the frame energies and the peak for step 2, on the next k
 * samples: high-passed in place, each whole frame's mean square into the
 * scratch. Rounding the filtered samples back to 16 bits costs nothing
 * audible: at the gain the board records with, the room's noise is several
 * LSB, and the rounding is a third of one.
 *
 * The loops over samples call nothing. A call in them (cosf, fminf, a float
 * division, which the S3 does in software) makes the compiler save and
 * restore every float register it holds around it, and it put that on every
 * sample: the first version spent 4/5 of its time doing so. Each sample is
 * worked out as it was when this ran on a whole clip: a frame's sum starts at
 * 0 and adds its samples in order, wherever the runs fed begin and end. */
void cleanup_stream_feed(cleanup_stream_t *s, int16_t *pcm, size_t k)
{
    if (s == NULL || !s->ok || pcm == NULL) {
        return;
    }
    k = k < s->max_n - s->fed ? k : s->max_n - s->fed;
    biquad_t q          = s->q;
    float sum           = s->sum, most = s->most, settled = s->settled;
    float *const recent = s->recent;
    size_t at = s->fed, in_frame = s->in_frame;
    while (k > 0) {
        /* To the end of the frame, or of the run (a frame of 0 samples:
         * below 50 Hz, no frames at all). */
        const size_t m = s->frame == 0 || s->frame - in_frame > k ? k : s->frame - in_frame;
        if (recent == NULL) {
            for (size_t i = 0; i < m; i++) {
                const float y = step(&q, (float)pcm[i]);
                pcm[i]        = to_pcm(y);
                sum += y * y;
                most = fabsf(y) > most ? fabsf(y) : most;
            }
        } else {
            /* The same, and each |y| kept: the slot it takes held the one fed
             * CLEANUP_RECENT samples before (0 until then), which now counts
             * as settled. */
            for (size_t i = 0; i < m; i++) {
                const float y = step(&q, (float)pcm[i]);
                pcm[i]        = to_pcm(y);
                sum += y * y;
                most          = fabsf(y) > most ? fabsf(y) : most;
                float *slot   = &recent[(at + i) & (CLEANUP_RECENT - 1)];
                settled       = *slot > settled ? *slot : settled;
                *slot         = fabsf(y);
            }
        }
        pcm += m, k -= m, at += m, in_frame += m;
        if (in_frame == s->frame) {
            s->energy[at / s->frame - 1] = sum * s->per_frame;
            sum                          = 0.0f;
            in_frame                     = 0;
        }
    }
    s->q = q, s->sum = sum, s->most = most, s->settled = settled;
    s->fed = at, s->in_frame = in_frame;
}

/* Step 2: the speech level, from the energies of the clip's frames. level
 * has room for one float a frame. */
static void measure(const float *energy, float *level, size_t frames, cleanup_report_t *r)
{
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
    /* Every frame's level, once. Selecting the top reorders the middle
     * frames only among themselves, so the array still holds every frame's
     * level when the floor is selected from all of them. */
    for (size_t f = 0; f < frames; f++) {
        level[f] = level_dbfs(energy[f]);
    }
    const float top   = percentile(level + first, count, 0.95f);
    const float noise = percentile(level, frames, 0.10f);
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

bool cleanup_stream_begin(cleanup_stream_t *s, uint32_t rate, const cleanup_params_t *p, float *scratch,
                          size_t max_n, float *recent)
{
    if (s == NULL) {
        return false;
    }
    s->ok                  = false;
    const size_t lookahead = (size_t)rate * LOOKAHEAD_MS / 1000;
    if (rate == 0 || p == NULL || lookahead + 1 >= RING || (cleanup_frames(max_n, rate) > 0 && scratch == NULL)) {
        return false;
    }
    /* At or past half the rate the filter is unstable, and a limiter whose
     * ceiling the gain puts below one LSB limits everything to nothing. */
    if (!(p->highpass_hz >= 0.0f && p->highpass_hz < (float)rate / 2.0f) || !(p->max_gain_db >= 0.0f) ||
        !(p->ceiling_dbfs <= 0.0f) || p->ceiling_dbfs - p->max_gain_db < -90.0f) {
        return false;
    }
    const size_t frame = (size_t)rate * CLEANUP_FRAME_MS / 1000;
    *s                 = (cleanup_stream_t){
                        .p         = *p,
                        .rate      = rate,
                        .ok        = true,
                        .q         = highpass(p->highpass_hz, rate),
                        .frame     = frame,
                        .per_frame = 1.0f / (float)(frame ? frame : 1),
                        .max_n     = max_n,
                        .energy    = scratch,
                        .recent    = recent,
    };
    for (size_t i = 0; recent != NULL && i < CLEANUP_RECENT; i++) {
        recent[i] = 0.0f;
    }
    return true;
}

static void apply(int16_t *pcm, size_t n, uint32_t rate, const cleanup_params_t *p, cleanup_report_t *r,
                  float largest);

float cleanup_stream_peak(const cleanup_stream_t *s, size_t n)
{
    if (n >= s->fed) {
        return s->most;
    }
    /* What was fed before the samples recent holds, and those of them in the clip. */
    if (s->recent != NULL && s->fed - n <= CLEANUP_RECENT) {
        float most = s->settled;
        for (size_t i = s->fed > CLEANUP_RECENT ? s->fed - CLEANUP_RECENT : 0; i < n; i++) {
            const float v = s->recent[i & (CLEANUP_RECENT - 1)];
            most          = v > most ? v : most;
        }
        return most;
    }
    return s->recent != NULL ? s->settled : s->most; /* more than the clip's: cleanup.h, apply() */
}

bool cleanup_stream_finish(cleanup_stream_t *s, int16_t *pcm, size_t n, cleanup_report_t *r)
{
    if (s == NULL || !s->ok || pcm == NULL || n == 0 || n > s->fed || r == NULL) {
        return false;
    }
    s->ok            = false; /* levelled twice would be gained twice */
    const float most = cleanup_stream_peak(s, n);

    /* The frames wholly in the clip; the levels go after their energies, over
     * those of frames past its end. */
    *r                  = (cleanup_report_t){0};
    const size_t frames = cleanup_frames(n, s->rate);
    measure(s->energy, s->energy + frames, frames, r);
    if (r->speech) {
        r->gain_db = fminf(fmaxf(s->p.target_dbfs - r->speech_dbfs, 0.0f), s->p.max_gain_db);
    }
    apply(pcm, n, s->rate, &s->p, r, most + 1.0f); /* + 1: the rounding to 16 bits */
    return true;
}

bool cleanup_run(int16_t *pcm, size_t n, uint32_t rate, const cleanup_params_t *p, float *scratch,
                 cleanup_report_t *r)
{
    cleanup_stream_t s;
    if (pcm == NULL || n == 0 || r == NULL || !cleanup_stream_begin(&s, rate, p, scratch, n, NULL)) {
        return false;
    }
    cleanup_stream_feed(&s, pcm, n);
    return cleanup_stream_finish(&s, pcm, n, r);
}

/* Steps 3 and 4 on the high-passed clip. largest is its largest |sample|
 * before the rounding to 16 bits, plus one, or anything larger
 * (cleanup_stream_peak()'s upper bound): the result is the same. Exact, it
 * sends the clip through the limiter whenever a sample is over the limit (the
 * limit is ceiling / gain rounded down, a sample is at most its float + 0.5,
 * and largest is the largest float + 1, so a sample over the limit means
 * largest * gain > ceiling). A larger one can only also send clips with no
 * sample over the limit, and for those the limiter's reduction never leaves 1
 * (1 released is 1): it writes to_pcm(pcm * gain * 1.0f), which is the plain
 * multiply's to_pcm(pcm * gain) (times 1.0f is exact, and nothing is fused
 * into the product: to_pcm compares it before adding to it), limits nothing
 * and reports no reduction. test_cleanup_equiv.c checks it on clips cut
 * deeper than CLEANUP_RECENT. */
static void apply(int16_t *pcm, size_t n, uint32_t rate, const cleanup_params_t *p, cleanup_report_t *r,
                  float largest)
{
    const size_t lookahead = (size_t)rate * LOOKAHEAD_MS / 1000;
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
    /* When one does, the queue is needed only where a sample's window holds
     * a sample over the limit, which a scan ahead finds. Anywhere else a
     * sample wants no reduction, and all the queue's step does is let the
     * reduction go: so does the first loop below, without the queue. Once
     * the reduction has settled where its release leaves it unchanged (1, or
     * the float just below 1, which the release rounds back to for ever) and
     * that counts as no limiting (0.999 and up), the second only multiplies.
     * The output and the report are the queue's alone, bit for bit
     * (test/host/test_cleanup_equiv.c). */
    size_t over = 0; /* the scan: nothing over the limit in [i, over); pcm[over] is, or is not read yet, or over is n */
    for (size_t i = 0; needs_limiter && i < n;) {
        over                 = over > i ? over : i;
        const size_t horizon = n - i > lookahead + SCAN ? i + lookahead + SCAN : n;
        while (over < horizon && (pcm[over] < 0 ? -(int32_t)pcm[over] : pcm[over]) <= limit) {
            over++;
        }
        const size_t clear = over == n ? n : over > lookahead ? over - lookahead : 0; /* windows before it are clear */
        if (i < clear) {
            for (; i < clear; i++) {
                const float released = 1.0f - (1.0f - current) * release;
                if (released == current && current >= 0.999f) {
                    break;
                }
                current = released;
                if (current < 0.999f) {
                    limited++;
                    lowest = current < lowest ? current : lowest;
                }
                pcm[i] = to_pcm((float)pcm[i] * gain * current);
            }
            for (; i < clear; i++) {
                pcm[i] = to_pcm((float)pcm[i] * gain * current);
            }
            head = tail = 0; /* the queue starts again from i */
            next        = i;
            continue;
        }
        /* pcm[over] is over the limit, and the window of every sample from i to over holds it: the queue's step. */
        for (; i <= over; i++) {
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
}
