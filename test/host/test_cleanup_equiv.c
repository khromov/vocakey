/* The level stage against a frozen copy of itself (cleanup_ref.c, as it was
 * at 30eeb1f): byte-identical PCM and identical report fields, over a few
 * hundred deterministic clips. It passes trivially until someone makes
 * cleanup.c faster (PERF_REPORT.md, L6), and then it is what says the
 * transcriber still hears exactly the same audio.
 *
 * No golden checksums: the inputs and the outputs are floats run through
 * libm, which differs between macOS and glibc. Both copies are compiled into
 * this one binary with the same flags, so they meet the same libm and the
 * same code generation. The Makefile builds it twice: as the other tests are,
 * and as the device builds cleanup.c (-O2, with a*b+c contracted into fused
 * multiply-adds, which the S3's FPU has).
 *
 *   ./test_cleanup_equiv                  the generated clips
 *   ./test_cleanup_equiv A.wav B.wav ...  also these (16-bit mono), at +0,
 *                                         +6 and +12 dB, 30 tail cuts each,
 *                                         and all of them end to end
 *
 * `make equiv-clips` runs the second form on scripts/audio-tap/clips/ when
 * that directory exists. Those are the owner's voice: they never leave this
 * computer, and nothing about them is printed beyond counts.
 *
 * Every case also goes through the stream (cleanup_stream_*), as the
 * recorder feeds it (PERF_REPORT.md L7): in runs of 1, 77, 80, 160 and 320
 * samples and of random lengths, followed by a tail of up to 2,000 more
 * samples that the clip then ends before (what audio_record_cut() takes
 * off), quiet or loud, which must not count. The same bytes and report as
 * cleanup_ref.c's on the clip, and the same peak as a stream fed only the
 * clip. `make equiv-mutants` checks that these catch a stream that gets any
 * of that wrong. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/cleanup.h"
#include "test_util.h"

/* cleanup_ref.c */
bool cleanup_run_ref(int16_t *pcm, size_t n, uint32_t rate, const cleanup_params_t *p, float *scratch,
                     cleanup_report_t *r);
size_t cleanup_frames_ref(size_t n, uint32_t rate);
extern const cleanup_params_t CLEANUP_DEFAULTS_REF;

#define PI_D 3.14159265358979 /* M_PI is not C11 */
#ifdef EQUIV_AS_DEVICE
#define NAME "cleanup eq -O2"
#else
#define NAME "cleanup equiv"
#endif
#define MAX_N ((size_t)16000 * 130)

static int16_t *src, *a, *b, *c, *tails;
static float *sa, *sb, *sc, *recent;
static size_t cases, limited_cases, speech_cases, refused_cases, streamed, streamed_cut, streamed_deep, upper_cases;

static uint32_t rng = 1;
static uint32_t next_u32(void) /* xorshift32 */
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static double uni(void) { return (double)(next_u32() >> 8) / 16777216.0; } /* 0..1 */
/* The stream's own choices (run lengths, cuts), so the clips are the ones
 * they were before the stream was tested. */
static uint32_t srng = 7;
static uint32_t stream_u32(void)
{
    srng ^= srng << 13;
    srng ^= srng >> 17;
    srng ^= srng << 5;
    return srng;
}
static double bipolar(void) { return 2.0 * uni() - 1.0; }

static int16_t sat(double v)
{
    return (int16_t)(v >= 32767.0 ? 32767 : v <= -32768.0 ? -32768 : lrint(v));
}

static bool same_float(float x, float y) { return memcmp(&x, &y, sizeof(float)) == 0; }

static bool same_report(const cleanup_report_t *x, const cleanup_report_t *y)
{
    return x->speech == y->speech && same_float(x->speech_dbfs, y->speech_dbfs) &&
           same_float(x->noise_dbfs, y->noise_dbfs) && same_float(x->gain_db, y->gain_db) &&
           x->limited == y->limited && same_float(x->max_reduction_db, y->max_reduction_db);
}

/* Feeds pcm[0..total) in runs of `run` samples (0: random lengths, 1..700). */
static void feed_runs(cleanup_stream_t *s, int16_t *pcm, size_t total, size_t run)
{
    for (size_t at = 0; at < total;) {
        size_t k = run ? run : 1 + stream_u32() % 700;
        k        = k < total - at ? k : total - at;
        cleanup_stream_feed(s, pcm + at, k);
        at += k;
    }
}

/* The tails a stream is fed past the clip's end: a loud one (full-scale
 * clicks in loud noise, louder than any clip here: counted, it would move
 * the peak, the frames and the level), silence, and a quiet hiss. */
#define TAIL_MAX 24000
static const int16_t *tail_of(int kind)
{
    return tails + (size_t)(kind % 3) * TAIL_MAX;
}

/* The case once more through the stream, in runs of `run`, with `cut` more
 * samples of a tail fed after it, against what cleanup_ref.c made of it (b,
 * rb, okb). recent as the recorder has it, or NULL. */
static void stream_case_tail(const int16_t *in, size_t n, uint32_t rate, const cleanup_params_t *p, bool okb,
                             const cleanup_report_t *rb, size_t run, size_t cut, const int16_t *after, int tail,
                             bool with_recent, const char *what)
{
    memcpy(c, in, n * sizeof(int16_t));
    memcpy(c + n, after, cut * sizeof(int16_t));
    cleanup_stream_t s;
    memset(&s, 0x5A, sizeof(s));
    const bool begun = cleanup_stream_begin(&s, rate, p, sc, MAX_N, with_recent ? recent : NULL);
    feed_runs(&s, c, n + cut, run);
    /* The peak finish takes: the clip's own, as a stream fed only the clip has
     * it, while what came after is within CLEANUP_RECENT; never less. */
    if (begun) {
        cleanup_stream_t only;
        static int16_t *d;
        if (d == NULL && (d = malloc(MAX_N * sizeof(int16_t))) == NULL) exit(2);
        memcpy(d, in, n * sizeof(int16_t));
        CHECK(cleanup_stream_begin(&only, rate, p, sb, MAX_N, NULL));
        cleanup_stream_feed(&only, d, n);
        const float want = cleanup_stream_peak(&only, n), got = cleanup_stream_peak(&s, n);
        if (with_recent && cut <= CLEANUP_RECENT) {
            CHECK(same_float(got, want));
        } else {
            CHECK(got >= want);
        }
        /* A peak larger than the clip's that sends it through the limiter,
         * though its own would not: the case apply() argues is the same. */
        const float gain = powf(10.0f, rb->gain_db / 20.0f), ceiling = 32768.0f * powf(10.0f, p->ceiling_dbfs / 20.0f);
        upper_cases += okb && (got + 1.0f) * gain > ceiling && !((want + 1.0f) * gain > ceiling);
    }
    cleanup_report_t rc;
    memset(&rc, 0xA5, sizeof(rc));
    const bool okc = cleanup_stream_finish(&s, c, n, &rc);
    streamed++;
    streamed_cut += cut > 0;
    streamed_deep += cut > CLEANUP_RECENT || (!with_recent && cut > 0);
    CHECK_EQ_INT(okc, okb);
    CHECK_EQ_INT(begun, okb);
    const bool pcm_same = memcmp(c, b, n * sizeof(int16_t)) == 0;
    CHECK(pcm_same);
    const bool rep_same = !okc || same_report(&rc, rb);
    CHECK(rep_same);
    if (!pcm_same || !rep_same) {
        size_t first = 0;
        while (first < n && c[first] == b[first]) first++;
        fprintf(stderr, "    streamed: %s, n %zu, rate %u, runs of %zu, cut %zu (tail %d%s): first differing sample %zu\n",
                what, n, (unsigned)rate, run, cut, tail % 3, with_recent ? "" : ", no recent", first);
    }
    CHECK(!cleanup_stream_finish(&s, c, n, &rc)); /* once */
}

static void stream_case(const int16_t *in, size_t n, uint32_t rate, const cleanup_params_t *p, bool okb,
                        const cleanup_report_t *rb, size_t run, size_t cut, int tail, bool with_recent,
                        const char *what)
{
    stream_case_tail(in, n, rate, p, okb, rb, run, cut, tail_of(tail), tail, with_recent, what);
}

/* Which runs and cuts each case gets: every run length in turn, two per
 * case, and the cuts around a frame's edges, CLEANUP_RECENT's, and at
 * random up to 2,000. */
static const size_t RUNS[] = {1, 77, 80, 160, 320, 0};
static const size_t CUTS[] = {0,   1,   2,   31,  159, 160, 161,  319,  320,  321,
                              640, 961, 999, 1000, 1601, 1999, 2000, 2047, 2048, 0};
static size_t turn;

static void stream_cases(const int16_t *in, size_t n, uint32_t rate, const cleanup_params_t *p, bool okb,
                         const cleanup_report_t *rb, const char *what)
{
    for (int k = 0; k < 2; k++, turn++) {
        const size_t run = RUNS[turn % 6];
        size_t cut       = CUTS[turn % (sizeof(CUTS) / sizeof(CUTS[0]))];
        cut              = turn % 7 == 3 ? stream_u32() % 2001 : cut;
        stream_case(in, n, rate, p, okb, rb, run, cut, (int)(turn / 6), true, what);
    }
}

/* One case: the same input through both, everything compared; and through
 * the stream. */
static void run_case(const int16_t *in, size_t n, uint32_t rate, const cleanup_params_t *p, const char *what)
{
    memcpy(a, in, n * sizeof(int16_t));
    memcpy(b, in, n * sizeof(int16_t));
    cleanup_report_t ra, rb;
    memset(&ra, 0xA5, sizeof(ra));
    memset(&rb, 0xA5, sizeof(rb));
    const bool oka = cleanup_run(a, n, rate, p, sa, &ra);
    const bool okb = cleanup_run_ref(b, n, rate, p, sb, &rb);
    cases++;
    CHECK_EQ_INT(cleanup_frames(n, rate), cleanup_frames_ref(n, rate));
    CHECK_EQ_INT(oka, okb);
    const bool pcm_same = memcmp(a, b, n * sizeof(int16_t)) == 0;
    CHECK(pcm_same);
    if (!oka || !okb) {
        refused_cases++;
        if (!pcm_same) {
            fprintf(stderr, "    in: %s, n %zu, rate %u (refused)\n", what, n, (unsigned)rate);
        }
        stream_cases(in, n, rate, p, okb, &rb, what);
        return;
    }
    const bool rep_same = same_report(&ra, &rb);
    CHECK(rep_same);
    if (!pcm_same || !rep_same) {
        size_t first = 0;
        while (first < n && a[first] == b[first]) first++;
        fprintf(stderr, "    in: %s, n %zu, rate %u: first differing sample %zu; limited %u/%u\n", what, n,
                (unsigned)rate, first, (unsigned)ra.limited, (unsigned)rb.limited);
    }
    limited_cases += ra.limited > 0;
    speech_cases += ra.speech;
    stream_cases(in, n, rate, p, okb, &rb, what);
}

/* With the device's settings, then with a few others that reach other paths:
 * no high-pass, no gain, a lower ceiling, and arguments it must refuse. */
static void run_params(const int16_t *in, size_t n, uint32_t rate, const char *what, bool all)
{
    run_case(in, n, rate, &CLEANUP_DEFAULTS, what);
    CHECK(memcmp(&CLEANUP_DEFAULTS, &CLEANUP_DEFAULTS_REF, sizeof(cleanup_params_t)) == 0);
    if (!all) {
        return;
    }
    cleanup_params_t p = CLEANUP_DEFAULTS;
    p.highpass_hz      = 0.0f;
    run_case(in, n, rate, &p, what);
    p             = CLEANUP_DEFAULTS;
    p.max_gain_db = 0.0f;
    run_case(in, n, rate, &p, what);
    p              = CLEANUP_DEFAULTS;
    p.ceiling_dbfs = -12.0f;
    p.target_dbfs  = -14.0f;
    run_case(in, n, rate, &p, what);
    p             = CLEANUP_DEFAULTS;
    p.highpass_hz = (float)rate; /* refused */
    run_case(in, n, rate, &p, what);
}

/* Speech, roughly: syllables of 0.08-0.3 s (a few harmonics of a gliding
 * fundamental under a raised-cosine envelope), words of 1-4 syllables,
 * pauses between them, now and then a plosive thump; over a hiss. `level`
 * is the syllables' peak amplitude. */
static void make_speech(int16_t *out, size_t n, uint32_t rate, double level, double hiss, double dc)
{
    size_t i = (size_t)(rate * (0.05 + 0.3 * uni()));
    for (size_t k = 0; k < i && k < n; k++) out[k] = sat(dc + hiss * bipolar());
    while (i < n) {
        const int syllables = 1 + (int)(uni() * 3.99);
        for (int s = 0; s < syllables && i < n; s++) {
            const size_t len = (size_t)(rate * (0.08 + 0.22 * uni()));
            const double f0 = 90.0 + 170.0 * uni(), glide = (uni() - 0.5) * 60.0;
            const double amp = level * (0.3 + 0.7 * uni());
            const bool plosive = uni() < 0.15;
            double ph = 0.0;
            for (size_t k = 0; k < len && i < n; k++, i++) {
                const double t = (double)k / (double)len;
                const double env = 0.5 * (1.0 - cos(2.0 * PI_D * t));
                ph += 2.0 * PI_D * (f0 + glide * t) / rate;
                double v = sin(ph) + 0.6 * sin(2.0 * ph) + 0.4 * sin(3.0 * ph + 0.3) + 0.25 * sin(5.0 * ph);
                v *= amp * env / 2.25;
                if (plosive && k < rate / 40) { /* a 25 ms low thump at the start */
                    v += amp * 1.5 * sin(2.0 * PI_D * 45.0 * k / rate) * (1.0 - (double)k / (rate / 40));
                }
                out[i] = sat(dc + v + hiss * bipolar());
            }
        }
        const size_t gap = (size_t)(rate * (0.04 + (uni() < 0.2 ? 0.6 : 0.15) * uni()));
        for (size_t k = 0; k < gap && i < n; k++, i++) out[i] = sat(dc + hiss * bipolar());
    }
}

static void make_noise(int16_t *out, size_t n, double hiss, double dc)
{
    for (size_t i = 0; i < n; i++) out[i] = sat(dc + hiss * bipolar());
}

/* A quiet floor with a few isolated clicks: the gain is set by nothing, the
 * clicks alone reach the limiter. */
static void make_clicks(int16_t *out, size_t n, double hiss, int clicks, double height)
{
    make_noise(out, n, hiss, 0.0);
    for (int c = 0; c < clicks && n > 0; c++) {
        const size_t at = (size_t)(uni() * (double)n);
        const int width = 1 + (int)(uni() * 6.0);
        for (int k = 0; k < width && at + (size_t)k < n; k++) {
            out[at + (size_t)k] = sat((k % 2 ? -1.0 : 1.0) * height * (1.0 - 0.1 * k));
        }
    }
}

/* Full-scale clipping: a loud tone squared off at both rails. */
static void make_clipped(int16_t *out, size_t n, uint32_t rate)
{
    for (size_t i = 0; i < n; i++) out[i] = sat(60000.0 * sin(2.0 * PI_D * 220.0 * (double)i / rate));
}

static void scaled(int16_t *out, const int16_t *in, size_t n, double db)
{
    const double g = pow(10.0, db / 20.0);
    for (size_t i = 0; i < n; i++) out[i] = sat((double)in[i] * g);
}

/* What audio_record_cut() leaves: the same recording with its tail cut off
 * at various points (the BOOT button's click comes off the end). */
static void tail_cuts(const int16_t *in, size_t n, uint32_t rate, const char *what, int count, size_t most)
{
    for (int k = 0; k < count; k++) {
        const size_t cut = count > 1 ? most * (size_t)k / (size_t)(count - 1) : 0;
        if (cut >= n) continue;
        run_params(in, n - cut, rate, what, false);
        /* And the stream fed the whole recording, as the recorder feeds it,
         * the clip then ending before its last `cut` samples. */
        memcpy(b, in, (n - cut) * sizeof(int16_t));
        cleanup_report_t rb;
        const bool okb = cleanup_run_ref(b, n - cut, rate, &CLEANUP_DEFAULTS, sb, &rb);
        stream_case_tail(in, n - cut, rate, &CLEANUP_DEFAULTS, okb, &rb, RUNS[(size_t)k % 6], cut, in + n - cut, 0,
                         true, what);
    }
}

static void generated(void)
{
    static const uint32_t rates[] = {16000, 16000, 16000, 8000, 44100};
    int16_t *tmp = malloc(MAX_N * sizeof(int16_t));
    if (tmp == NULL) exit(2);

    /* Speech at every level the microphone gives and then some: quiet (the
     * gain is capped), typical (-45 dBFS-ish), loud (no gain, the limiter on
     * close plosives), with and without DC, at several lengths. */
    static const double levels[] = {40.0, 300.0, 1500.0, 6000.0, 16000.0, 30000.0};
    static const double secs[] = {0.31, 1.0, 2.7, 5.0, 11.3};
    for (size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); r++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            for (size_t s = 0; s < sizeof(secs) / sizeof(secs[0]); s++) {
                if (r >= 3 && s >= 3) continue; /* other rates: short ones are enough */
                const size_t n = (size_t)(secs[s] * rates[r]);
                const double hiss = (r + l + s) % 3 == 0 ? 0.0 : 1.0 + 6.0 * uni();
                const double dc = (l + s) % 4 == 1 ? 400.0 * bipolar() : 0.0;
                make_speech(src, n, rates[r], levels[l], hiss, dc);
                run_params(src, n, rates[r], "speech", s < 3);
                if (rates[r] == 16000 && r == 0 && (s == 1 || s == 3)) {
                    tail_cuts(src, n, rates[r], "speech, tail cut", 30, 2000);
                }
                if (r == 0 && s == 2) { /* louder copies, clipping at the top */
                    scaled(tmp, src, n, 6.0);
                    run_params(tmp, n, rates[r], "speech +6 dB", false);
                    scaled(tmp, src, n, 12.0);
                    run_params(tmp, n, rates[r], "speech +12 dB", false);
                    scaled(tmp, src, n, 24.0);
                    run_params(tmp, n, rates[r], "speech +24 dB", false);
                }
            }
        }
    }

    /* Quiet speech with a single loud click: a large gain, and the click
     * alone sends it through the limiter, which then has to come back. */
    for (int k = 0; k < 12; k++) {
        const size_t n = (size_t)(16000 * (1.0 + 4.0 * uni()));
        make_speech(src, n, 16000, 200.0 + 400.0 * uni(), 2.0, 0.0);
        for (int c = 0; c < 1 + k % 4; c++) {
            const size_t at = (size_t)(uni() * (double)n);
            src[at] = sat((c % 2 ? -1.0 : 1.0) * (5000.0 + 27000.0 * uni()));
        }
        run_params(src, n, 16000, "speech with clicks", k < 4);
    }

    /* Sparse peaks in a floor, quiet, silence, DC, clipping. */
    for (int k = 0; k < 8; k++) {
        const size_t n = (size_t)(16000 * (0.5 + 3.0 * uni()));
        make_clicks(src, n, k % 2 ? 0.0 : 3.0, 1 + k, 2000.0 + 30000.0 * uni());
        run_params(src, n, 16000, "clicks", true);
    }
    for (int k = 0; k < 4; k++) {
        const size_t n = (size_t)(16000 * (0.5 + 3.0 * uni()));
        make_noise(src, n, 1.0 + 20.0 * k, 0.0);
        run_params(src, n, 16000, "noise", true);
    }
    for (size_t n = 1; n <= 64000; n *= 4) {
        memset(src, 0, n * sizeof(int16_t));
        run_params(src, n, 16000, "silence", true);
    }
    static const double dcs[] = {1.0, -1.0, 1000.0, -12000.0, 32767.0, -32768.0};
    for (size_t k = 0; k < sizeof(dcs) / sizeof(dcs[0]); k++) {
        make_noise(src, 24000, 0.0, dcs[k]);
        run_params(src, 24000, 16000, "dc", true);
        make_speech(src, 24000, 16000, 800.0, 2.0, dcs[k] / 4.0);
        run_params(src, 24000, 16000, "speech on dc", false);
    }
    make_clipped(src, 32000, 16000);
    run_params(src, 32000, 16000, "clipped tone", true);
    make_speech(src, 48000, 16000, 90000.0, 4.0, 0.0); /* speech driven into both rails */
    run_params(src, 48000, 16000, "clipped speech", true);

    /* Odd and very short lengths: below a frame, a frame and either side of
     * it, below and either side of the guard frames, below the fades. */
    static const size_t odd[] = {1,   2,   3,   5,   31,   32,   33,   80,   159,  160,  161,  319,  320,
                                 321, 641, 999, 1601, 3199, 3200, 3201, 9599, 9600, 9601, 11199, 11200, 16001};
    make_speech(tmp, 16001, 16000, 3000.0, 3.0, 0.0);
    for (size_t k = 0; k < sizeof(odd) / sizeof(odd[0]); k++) {
        run_params(tmp, odd[k], 16000, "odd length", true);
    }

    /* One long clip, about the length of the longest dictation the device
     * keeps, at the loudness that engages the limiter. */
    make_speech(src, (size_t)16000 * 120, 16000, 20000.0, 3.0, 0.0);
    run_params(src, (size_t)16000 * 120, 16000, "120 s speech", false);
    free(tmp);
}

/* A quiet floor with a tone burst in its middle third (speech, to the
 * measure: about +9 dB of gain), and full-scale samples at the given places,
 * alternately positive and negative, `width` in a row. */
static void make_peaks(int16_t *out, size_t n, const size_t *at, int count, int width)
{
    for (size_t i = 0; i < n; i++) {
        const bool burst = i >= n / 3 && i < 2 * n / 3;
        out[i] = sat(3.0 * bipolar() + (burst ? 1000.0 * sin(2.0 * PI_D * 300.0 * (double)i / 16000.0) : 0.0));
    }
    for (int c = 0; c < count; c++) {
        for (int k = 0; k < width && at[c] + (size_t)k < n; k++) {
            out[at[c] + (size_t)k] = (c + k) % 2 ? -32768 : 32767;
        }
    }
}

/* The limiter's shortcuts (PERF_REPORT.md L6) at their edges: the limiter's
 * queue runs only where a look-ahead window holds a sample over the limit,
 * found by a scan that looks a stretch ahead at a time; elsewhere the
 * reduction is let go without it, and once it has settled samples are only
 * multiplied. So: peaks in the first window, at the look-ahead's edge, on
 * the clip's last samples, around where the scan's stretches end, back to
 * back, just before and after the reduction settles, runs of them, and very
 * short clips. Each with every parameter set: with the high-pass off, the
 * peaks stay exactly where they are put. */
static void limiter_edges(void)
{
    const size_t la = 16000 * 2 / 1000, n = 8000; /* LOOKAHEAD_MS in samples; 0.5 s */
    size_t at[2];
    for (size_t p = 0; p < 2 * la + 4; p++) { /* the first windows */
        at[0] = p;
        make_peaks(src, n, at, 1, 1);
        run_params(src, n, 16000, "peak near the start", true);
    }
    for (size_t p = n - 2 * la - 4; p < n; p++) { /* the last windows, and the last sample */
        at[0] = p;
        make_peaks(src, n, at, 1, 1);
        run_params(src, n, 16000, "peak near the end", true);
    }
    for (size_t p = 990; p < 1110; p++) { /* where the scan's first stretch (1024 past a window) ends */
        at[0] = p;
        make_peaks(src, n, at, 1, 1);
        run_params(src, n, 16000, "peak at a scan edge", true);
    }
    for (size_t p = 2040; p < 2140; p += 3) { /* and its second */
        at[0] = p;
        make_peaks(src, n, at, 1, 1);
        run_params(src, n, 16000, "peak at a scan edge", true);
    }
    for (size_t d = 1; d < 2 * la + 4; d++) { /* two, their windows overlapping, touching, apart */
        at[0] = 3000, at[1] = 3000 + d;
        make_peaks(src, n, at, 2, 1);
        run_params(src, n, 16000, "peaks back to back", true);
    }
    /* No gain and no high-pass: the limit is the ceiling, and a sample stays
     * what it is. One at the limit, one either side. */
    cleanup_params_t flat = CLEANUP_DEFAULTS;
    flat.max_gain_db      = 0.0f;
    flat.highpass_hz      = 0.0f;
    const int32_t limit   = (int32_t)(32768.0f * powf(10.0f, flat.ceiling_dbfs / 20.0f));
    for (int32_t v = limit - 1; v <= limit + 2; v++) {
        make_peaks(src, n, at, 0, 1);
        src[3000]  = (int16_t)v;
        src[n - 1] = (int16_t)-v;
        run_case(src, n, 16000, &flat, "a sample at the limit");
    }
    for (int w = 2; w <= (int)(2 * la + 2); w += 5) { /* runs over the limit */
        at[0] = 1040;
        make_peaks(src, n, at, 1, w);
        run_params(src, n, 16000, "a run of peaks", true);
        at[0] = n - (size_t)w;
        make_peaks(src, n, at, 1, w);
        run_params(src, n, 16000, "a run of peaks at the end", true);
    }

    /* A second peak as the reduction from the first settles. Settles: the
     * release's fixed point (1 - 2^-24 or 1), from a full-scale sample's
     * reduction with no gain. Worked out here in floats much as cleanup.c
     * does it; a compiler may round a step differently, so the second peak
     * sweeps well either side of it. */
    const float release = expf(-1.0f / (16000.0f * 60.0f / 1000.0f));
    float c = (float)(((uint32_t)limit << 16) / 32768u) * (1.0f / 65536.0f);
    size_t settle = 0;
    while (1.0f - (1.0f - c) * release != c) {
        c = 1.0f - (1.0f - c) * release;
        settle++;
    }
    CHECK(settle > 5000 && settle < 30000);
    const size_t m = 2000 + settle + 2 * la + 400;
    for (size_t d = settle + la - 60; d <= settle + la + 60; d++) {
        at[0] = 1000, at[1] = 1000 + d;
        make_peaks(src, m, at, 2, 1);
        run_case(src, m, 16000, &flat, "a peak as the reduction settles"); /* the reduction worked out above */
        run_case(src, m, 16000, &CLEANUP_DEFAULTS, "a peak as the reduction settles");
    }

    /* Speech that the gain raises, long after a peak's reduction has settled
     * (at 1 - 2^-24, not 1): eight seconds of samples multiplied by both. */
    for (int k = 0; k < 3; k++) {
        const size_t len = (size_t)16000 * 10;
        make_noise(src, len, 3.0, 0.0);
        const double amp = 500.0 + 700.0 * k, hz = 190.0 + 40.0 * k;
        for (size_t i = 16000; i < len - 16000; i++) {
            src[i] = sat(3.0 * bipolar() + amp * sin(2.0 * PI_D * hz * (double)i / 16000.0));
        }
        src[4800 + (size_t)k] = k % 2 ? -32768 : 32767;
        run_params(src, len, 16000, "speech after a settled reduction", true);
    }

    /* Very short clips, a peak anywhere in them. */
    for (size_t k = 1; k <= 3 * la; k++) {
        for (size_t p = 0; p < k; p += 1 + k / 8) {
            at[0] = p;
            make_peaks(src, k, at, 1, 1);
            run_params(src, k, 16000, "a short clip with a peak", true);
        }
    }
}

/* The stream on its own, every run length against every cut up to 2,000 on
 * a few clips; then cuts deeper than CLEANUP_RECENT, and streams with no
 * recent at all, where finish has only an upper bound of the peak: with the
 * loud tail that sends clips through the limiter which nothing in them
 * reaches (apply()). */
static void stream_matrix(void)
{
    static const struct {
        double secs, level;
        bool loud;
    } clip[] = {{3.1, 1500.0, false}, {2.3, 20000.0, true}, {0.6, 300.0, false}};
    static const size_t deep[] = {2049, 2050, 2500, 4096, 9000, 16001, 24000};
    for (size_t k = 0; k < sizeof(clip) / sizeof(clip[0]); k++) {
        const size_t n = (size_t)(clip[k].secs * 16000);
        make_speech(src, n, 16000, clip[k].level, 3.0, 0.0);
        if (clip[k].loud) src[n / 2] = 32767;
        memcpy(b, src, n * sizeof(int16_t));
        cleanup_report_t rb;
        const bool okb = cleanup_run_ref(b, n, 16000, &CLEANUP_DEFAULTS, sb, &rb);
        for (size_t r = 0; r < 6; r++) {
            for (size_t cut = 0; cut <= 2000; cut += 1 + cut / 4 + (r == 5 ? stream_u32() % 50 : 0)) {
                stream_case(src, n, 16000, &CLEANUP_DEFAULTS, okb, &rb, RUNS[r], cut, (int)(cut % 3), true,
                            "matrix");
            }
        }
        for (size_t d = 0; d < sizeof(deep) / sizeof(deep[0]); d++) {
            for (int t = 0; t < 3; t++) {
                stream_case(src, n, 16000, &CLEANUP_DEFAULTS, okb, &rb, RUNS[d % 6], deep[d], t, true, "deep cut");
                stream_case(src, n, 16000, &CLEANUP_DEFAULTS, okb, &rb, RUNS[(d + 1) % 6], deep[d] - 2040, t,
                            false, "no recent");
            }
        }
    }
    /* Quiet speech whose gain the loud tail's peak would push over the
     * ceiling: the upper bound at work, with every parameter set. */
    for (int k = 0; k < 40; k++) {
        const size_t n = (size_t)(16000 * (0.4 + 2.0 * uni()));
        make_speech(src, n, 16000, 100.0 + 3000.0 * uni(), 2.0, 0.0);
        cleanup_params_t p = CLEANUP_DEFAULTS;
        p.highpass_hz      = k % 3 == 1 ? 0.0f : p.highpass_hz;
        p.ceiling_dbfs     = k % 5 == 2 ? -12.0f : p.ceiling_dbfs;
        memcpy(b, src, n * sizeof(int16_t));
        cleanup_report_t rb;
        const bool okb = cleanup_run_ref(b, n, 16000, &p, sb, &rb);
        stream_case(src, n, 16000, &p, okb, &rb, RUNS[k % 6], 2049 + stream_u32() % 20000, 0, true, "deep, loud");
        stream_case(src, n, 16000, &p, okb, &rb, RUNS[(k + 2) % 6], 1 + stream_u32() % 2000, 0, false,
                    "no recent, loud");
    }
}

/* ---------- Real clips, opt-in (make equiv-clips) ---------- */

static uint32_t rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* The samples of a 16-bit mono PCM WAV, or 0 if it is not one. */
static size_t read_wav(const char *path, int16_t *out, size_t cap, uint32_t *rate)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) return 0;
    unsigned char h[12];
    size_t got = 0;
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) goto out;
    bool fmt_ok = false;
    for (;;) {
        unsigned char c[8];
        if (fread(c, 1, 8, f) != 8) break;
        const uint32_t len = rd32(c + 4);
        if (!memcmp(c, "fmt ", 4)) {
            unsigned char fm[16];
            if (len < 16 || fread(fm, 1, 16, f) != 16) break;
            fmt_ok = rd16(fm) == 1 && rd16(fm + 2) == 1 && rd16(fm + 14) == 16;
            *rate = rd32(fm + 4);
            fseek(f, (long)(len - 16 + (len & 1)), SEEK_CUR);
        } else if (!memcmp(c, "data", 4)) {
            if (!fmt_ok) break;
            size_t want = len / 2 < cap ? len / 2 : cap;
            got = fread(out, sizeof(int16_t), want, f); /* little-endian hosts only, like everything here */
            break;
        } else {
            fseek(f, (long)(len + (len & 1)), SEEK_CUR);
        }
    }
out:
    fclose(f);
    return got;
}

static void clips(int argc, char **argv)
{
    int16_t *all = malloc(MAX_N * sizeof(int16_t)), *tmp = malloc(MAX_N * sizeof(int16_t));
    if (all == NULL || tmp == NULL) exit(2);
    size_t total = 0, used = 0;
    for (int i = 1; i < argc; i++) {
        uint32_t rate = 0;
        const size_t n = read_wav(argv[i], src, MAX_N, &rate);
        if (n == 0 || rate != 16000) continue;
        used++;
        for (int db = 0; db <= 12; db += 6) {
            scaled(tmp, src, n, (double)db);
            run_params(tmp, n, rate, "a clip", db == 0);
            tail_cuts(tmp, n, rate, "a clip, tail cut", 30, 2000);
        }
        const size_t take = total + n <= (size_t)16000 * 120 ? n : (size_t)16000 * 120 - total;
        memcpy(all + total, src, take * sizeof(int16_t));
        total += take;
    }
    if (total > 0) run_params(all, total, 16000, "the clips end to end", false);
    printf("     %zu clip(s) of %d file(s), %.1f s end to end\n", used, argc - 1, total / 16000.0);
    free(all);
    free(tmp);
}

int main(int argc, char **argv)
{
    src = malloc(MAX_N * sizeof(int16_t));
    a = malloc(MAX_N * sizeof(int16_t));
    b = malloc(MAX_N * sizeof(int16_t));
    c = malloc((MAX_N + TAIL_MAX) * sizeof(int16_t));
    tails = malloc(3 * TAIL_MAX * sizeof(int16_t));
    sa = malloc(2 * (MAX_N / 80 + 2) * sizeof(float)); /* two floats a frame; a 20 ms frame is >= 160 samples */
    sb = malloc(2 * (MAX_N / 80 + 2) * sizeof(float));
    sc = malloc(2 * (MAX_N / 80 + 2) * sizeof(float));
    recent = malloc(CLEANUP_RECENT * sizeof(float));
    if (!src || !a || !b || !c || !tails || !sa || !sb || !sc || !recent) return 2;
    for (size_t i = 0; i < TAIL_MAX; i++) {
        const double u = (double)(stream_u32() >> 8) / 8388608.0 - 1.0; /* -1..1, not from the clips' generator */
        tails[i]                = i % 97 < 3 ? (i % 2 ? 32767 : -32768) : sat(20000.0 * u);
        tails[TAIL_MAX + i]     = 0;
        tails[2 * TAIL_MAX + i] = sat(4.0 * u);
    }

    generated();
    limiter_edges();
    stream_matrix();
    if (argc > 1) clips(argc, argv);

    /* Proof the cases reach the paths that matter, not only that they agree. */
    CHECK(limited_cases >= 20);
    CHECK(speech_cases >= 50);
    CHECK(refused_cases >= 20);
    CHECK(streamed >= 2 * cases && streamed_cut >= cases && streamed_deep >= 100);
    CHECK(upper_cases >= 20);
    if (tests_failed == 0) {
        printf("PASS %-14s %3d checks (%zu clips: %zu limited, %zu speech, %zu refused; streamed %zu, %zu cut, "
               "%zu deep, %zu on an upper bound)\n", NAME, tests_run, cases, limited_cases, speech_cases,
               refused_cases, streamed, streamed_cut, streamed_deep, upper_cases);
        return 0;
    }
    printf("FAIL %-14s %d/%d checks failed\n", NAME, tests_failed, tests_run);
    return 1;
}
