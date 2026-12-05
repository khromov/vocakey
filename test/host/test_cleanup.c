#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "core/cleanup.h"
#include "test_util.h"

#define RATE 16000
#define PI   3.14159265358979 /* M_PI is not C11 */

static int16_t pcm[RATE * 3];
static float scratch[2 * 3 * RATE / 320 + 2];

/* A deterministic hiss of about `amp` LSB RMS. */
static unsigned seed = 1;
static float hiss(float amp)
{
    seed = seed * 1103515245u + 12345u;
    return amp * 1.732f * (2.0f * (float)((seed >> 8) & 0xFFFF) / 65535.0f - 1.0f);
}

/* `secs` of hiss at noise_rms, with a 1 kHz tone at tone_dbfs RMS standing
 * in for speech from 0.2 to 0.9 s and from 1.1 to 1.8 s. */
static size_t speechlike(float secs, float noise_rms, float tone_dbfs)
{
    const size_t n   = (size_t)(secs * RATE);
    const float amp = 32768.0f * powf(10.0f, tone_dbfs / 20.0f) * 1.41421f;
    for (size_t i = 0; i < n; i++) {
        const float t = (float)i / RATE;
        const bool on = (t >= 0.2f && t < 0.9f) || (t >= 1.1f && t < 1.8f);
        float v       = hiss(noise_rms) + (on ? amp * sinf(2.0f * (float)PI * 1000.0f * t) : 0.0f);
        pcm[i]        = (int16_t)lrintf(fmaxf(fminf(v, 32767.0f), -32768.0f));
    }
    return n;
}

static float rms_dbfs(size_t from, size_t to)
{
    double sum = 0;
    for (size_t i = from; i < to; i++) sum += (double)pcm[i] * pcm[i];
    return (float)(10.0 * log10(sum / (double)(to - from) / (32768.0 * 32768.0)));
}

static int peak(size_t n)
{
    int p = 0;
    for (size_t i = 0; i < n; i++) p = abs(pcm[i]) > p ? abs(pcm[i]) : p;
    return p;
}

static void sine(size_t n, float hz, float amp)
{
    for (size_t i = 0; i < n; i++) pcm[i] = (int16_t)lrintf(amp * sinf(2.0f * (float)PI * hz * (float)i / RATE));
}

TEST_MAIN("cleanup", {
    cleanup_report_t r;
    const int ceiling = (int)(32768.0 * pow(10.0, -1.0 / 20.0)) + 1; /* -1 dBFS, plus rounding */

    /* --- the high-pass: rumble goes, the voice band stays (no gain: max 0 dB) --- */
    cleanup_params_t flat = CLEANUP_DEFAULTS;
    flat.max_gain_db      = 0.0f;
    sine(RATE, 30.0f, 8000.0f);
    const float before30 = rms_dbfs(RATE / 4, 3 * RATE / 4);
    CHECK(cleanup_run(pcm, RATE, RATE, &flat, scratch, &r));
    CHECK(before30 - rms_dbfs(RATE / 4, 3 * RATE / 4) > 15.0f); /* 2nd order at 100 Hz: ~21 dB down */
    sine(RATE, 1000.0f, 8000.0f);
    const float before1k = rms_dbfs(RATE / 4, 3 * RATE / 4);
    CHECK(cleanup_run(pcm, RATE, RATE, &flat, scratch, &r));
    CHECK(fabsf(before1k - rms_dbfs(RATE / 4, 3 * RATE / 4)) < 0.5f);

    /* --- quiet speech is brought to -24 dBFS, the floor rises with it --- */
    size_t n = speechlike(2.0f, 3.0f, -50.0f);
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(r.speech);
    CHECK(fabsf(r.speech_dbfs - -50.0f) < 1.0f);
    CHECK(fabsf(r.gain_db - 26.0f) < 1.0f);
    CHECK(fabsf(rms_dbfs((size_t)(0.3 * RATE), (size_t)(0.8 * RATE)) - -24.0f) < 1.0f);
    CHECK(r.noise_dbfs < -70.0f);
    const float clean_gain = r.gain_db;

    /* --- the same with a loud click at each end: the level does not move --- */
    n = speechlike(2.0f, 3.0f, -50.0f);
    for (size_t i = 0; i < 80; i++) {
        pcm[480 + i]     = (int16_t)(i % 2 ? 20000 : -20000); /* 30 ms in: what was the press tone */
        pcm[n - 640 + i] = (int16_t)(i % 2 ? 20000 : -20000); /* 40 ms before the end: the button */
    }
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(fabsf(r.gain_db - clean_gain) < 1.0f);
    CHECK(peak(n) <= ceiling); /* the clicks, raised 26 dB, were limited */
    CHECK(r.limited > 0);

    /* --- nothing but hiss: not speech, no gain --- */
    n = speechlike(2.0f, 3.0f, -200.0f);
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(!r.speech);
    CHECK_EQ_INT((int)r.gain_db, 0);
    CHECK(peak(n) < 40);

    /* --- very quiet speech gets at most +40 dB --- */
    n = speechlike(2.0f, 0.0f, -70.0f);
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(r.speech);
    CHECK(fabsf(r.gain_db - 40.0f) < 0.01f);

    /* --- loud speech is not turned down, only its peaks are limited --- */
    n = speechlike(2.0f, 3.0f, -6.0f); /* peaks at -3 dBFS */
    for (size_t i = RATE / 2; i < RATE / 2 + 16; i++) pcm[i] = 32767;
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK_EQ_INT((int)r.gain_db, 0);
    CHECK(peak(n) <= ceiling);

    /* --- the limiter path covers the last samples too: a loud clip, quiet at its very end --- */
    n = speechlike(2.0f, 3.0f, -50.0f);
    for (size_t i = RATE / 2; i < RATE / 2 + 16; i++) pcm[i] = 20000; /* raised 26 dB, this needs the limiter */
    for (size_t i = n - 400; i < n; i++) pcm[i] = (int16_t)(i % 2 ? 100 : -100);
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(r.limited > 0);
    CHECK(abs(pcm[n - 200]) > 500);
    /* Within the look-ahead of the end, and the fade: +26 dB and the fade make ~580, the fade alone ~30. */
    CHECK(abs(pcm[n - 30]) > 200);

    /* --- the limiter looks ahead and lets go slowly --- */
    /* Speech-like at -50 dBFS (so +26 dB, about x20), with a spike at k. k-16 and k+160 are sine peaks. */
    {
        const size_t k = 8004 + 16;
        n = speechlike(2.0f, 3.0f, -50.0f);
        int16_t before[3];
        before[0] = pcm[k - 16], before[1] = pcm[k + 160], before[2] = pcm[k + 4000];
        for (size_t i = k; i < k + 4; i++) pcm[i] = 20000;
        CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
        const float g = powf(10.0f, r.gain_db / 20.0f);
        /* 1 ms before the spike the gain is already down: without a look-ahead it would still be g. */
        CHECK(fabsf((float)pcm[k - 16]) < 0.5f * g * fabsf((float)before[0]));
        /* 10 ms after, it is still coming back: an instant release would be at g again. */
        CHECK(fabsf((float)pcm[k + 160]) < 0.5f * g * fabsf((float)before[1]));
        /* 250 ms after, it is back. */
        CHECK(fabsf((float)pcm[k + 4000]) > 0.9f * g * fabsf((float)before[2]));
        CHECK(r.max_reduction_db > 20.0f); /* 20000 x 20 brought down to -1 dBFS */
    }

    /* --- a floor with a little more in places is not speech: the top must stand 10 dB clear --- */
    /* Hiss at 30 LSB, and the bursts lifting their frames by ~9 dB: active by the noise + 8 threshold, but not
     * speech. */
    n = speechlike(2.0f, 30.0f, 20.0f * log10f(30.0f * sqrtf(powf(10.0f, 0.9f) - 1.0f) / 32768.0f));
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(!r.speech);
    CHECK_EQ_INT((int)r.gain_db, 0);

    /* --- the fade in is long: the first 10 ms are 20 dB down, the end only 5 ms --- */
    n = speechlike(2.0f, 3.0f, -50.0f);
    for (size_t i = 0; i < n; i++) pcm[i] = (int16_t)(i % 2 ? 300 : -300);
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(rms_dbfs(0, 160) < rms_dbfs(1600, 3200) - 20.0f);
    CHECK(rms_dbfs(n - 240, n - 80) > rms_dbfs(1600, 3200) - 1.0f); /* the 5 ms fade out leaves this alone */

    /* --- a one-word clip: the quiet is at the edges, the middle is all word --- */
    /* 120 ms of hiss, 600 ms of speech-like tone at -45 dBFS, 120 ms of hiss: the middle (all but 100 ms at each
     * end) is 30 frames of word and 2 of hiss, so a floor taken there is the word itself. */
    {
        const size_t len = (size_t)(0.84 * RATE);
        const float amp  = 32768.0f * powf(10.0f, -45.0f / 20.0f) * 1.41421f;
        for (size_t i = 0; i < len; i++) {
            const bool word = i >= (size_t)(0.12 * RATE) && i < (size_t)(0.72 * RATE);
            const float v   = hiss(3.0f) + (word ? amp * sinf(2.0f * (float)PI * 300.0f * (float)i / RATE) : 0.0f);
            pcm[i]          = (int16_t)lrintf(v);
        }
        CHECK(cleanup_run(pcm, len, RATE, &CLEANUP_DEFAULTS, scratch, &r));
        CHECK(r.speech);
        CHECK(fabsf(r.gain_db - 21.0f) < 1.0f);
        CHECK(r.noise_dbfs < -70.0f);
    }

    /* --- unusable settings are refused, the clip untouched --- */
    {
        int16_t keep[400];
        for (int i = 0; i < 400; i++) pcm[i] = keep[i] = (int16_t)(i * 37 % 2000 - 1000);
        cleanup_params_t bad = CLEANUP_DEFAULTS;
        bad.highpass_hz = 8000.0f; /* half the rate: unstable */
        CHECK(!cleanup_run(pcm, 400, RATE, &bad, scratch, &r));
        bad = CLEANUP_DEFAULTS;
        bad.ceiling_dbfs = -80.0f; /* with +40 dB, below one LSB */
        CHECK(!cleanup_run(pcm, 400, RATE, &bad, scratch, &r));
        bad = CLEANUP_DEFAULTS;
        bad.max_gain_db = -1.0f;
        CHECK(!cleanup_run(pcm, 400, RATE, &bad, scratch, &r));
        CHECK(memcmp(pcm, keep, sizeof(keep)) == 0);
    }

    /* --- nothing limited: the reduction is 0, not -0 --- */
    n = speechlike(2.0f, 3.0f, -50.0f);
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK_EQ_INT((int)r.limited, 0);
    CHECK(r.max_reduction_db == 0.0f && !signbit(r.max_reduction_db));

    /* --- the fades start and end at zero --- */
    n = speechlike(2.0f, 3.0f, -50.0f);
    for (size_t i = 0; i < n; i++) pcm[i] = (int16_t)(i % 2 ? 300 : -300);
    CHECK(cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK_EQ_INT(pcm[0], 0);
    CHECK(abs(pcm[n - 1]) <= 1);

    /* --- shorter than a frame: no level, but still filtered; bad arguments refused --- */
    CHECK(cleanup_run(pcm, 100, RATE, &CLEANUP_DEFAULTS, NULL, &r));
    CHECK(!r.speech);
    CHECK(!cleanup_run(NULL, 100, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(!cleanup_run(pcm, 0, RATE, &CLEANUP_DEFAULTS, scratch, &r));
    CHECK(!cleanup_run(pcm, n, RATE, &CLEANUP_DEFAULTS, NULL, &r)); /* frames need scratch */
    CHECK_EQ_INT((int)cleanup_frames(32000, RATE), 100);

    /* --- the stream: what it refuses, and its limits (test_cleanup_equiv.c checks its output) --- */
    {
        static int16_t want[RATE], got[RATE + 500];
        static float recent[CLEANUP_RECENT];
        cleanup_stream_t s;
        cleanup_report_t rw, rg;
        n = speechlike(1.0f, 3.0f, -40.0f);
        memcpy(want, pcm, sizeof(want));
        memcpy(got, pcm, sizeof(want));
        for (size_t i = RATE; i < RATE + 500; i++) got[i] = (int16_t)(i % 2 ? 30000 : -30000);
        CHECK(cleanup_run(want, n, RATE, &CLEANUP_DEFAULTS, scratch, &rw));
        /* No more than max_n is fed: the rest is left as it is. */
        CHECK(cleanup_stream_begin(&s, RATE, &CLEANUP_DEFAULTS, scratch, n, recent));
        cleanup_stream_feed(&s, got, 700);
        cleanup_stream_feed(&s, got + 700, n + 500 - 700);
        CHECK_EQ_INT(got[n], 30000 * (n % 2 ? 1 : -1));
        CHECK_EQ_INT((int)s.fed, (int)n);
        CHECK(!cleanup_stream_finish(&s, got, n + 1, &rg)); /* more than was fed */
        CHECK(cleanup_stream_finish(&s, got, n, &rg));
        CHECK(memcmp(got, want, n * sizeof(int16_t)) == 0);
        CHECK(rg.speech && rg.gain_db == rw.gain_db);
        CHECK(!cleanup_stream_finish(&s, got, n, &rg)); /* once */
        memcpy(want, got, sizeof(want));
        cleanup_stream_feed(&s, got, 100); /* finished: changes nothing */
        CHECK(memcmp(got, want, sizeof(want)) == 0);
        /* Refused as cleanup_run() refuses: then the feeds change nothing. */
        cleanup_params_t bad = CLEANUP_DEFAULTS;
        bad.highpass_hz      = RATE;
        CHECK(!cleanup_stream_begin(&s, RATE, &bad, scratch, n, recent));
        cleanup_stream_feed(&s, got, 100);
        CHECK(memcmp(got, want, sizeof(want)) == 0);
        CHECK(!cleanup_stream_finish(&s, got, 100, &rg));
        CHECK(!cleanup_stream_begin(&s, RATE, &CLEANUP_DEFAULTS, NULL, n, recent)); /* frames need scratch */
        CHECK(cleanup_stream_begin(&s, RATE, &CLEANUP_DEFAULTS, scratch, n, recent));
        CHECK(!cleanup_stream_finish(&s, got, 1, &rg)); /* nothing fed */
        CHECK(!cleanup_stream_finish(&s, got, 0, &rg));
    }
})
