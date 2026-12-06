/* Levelling a dictation before it is uploaded.
 *
 * The microphone records speech well below where recorded speech usually
 * sits (around -45 dBFS while talking at 12 dB of codec gain; -57 at the 0 dB
 * it used to record with), at a level that depends on how far away the mouth
 * was. A transcriber copes with quiet audio up to a
 * point and then gets worse (DSP_REPORT.md, section 3). So, once per clip,
 * after the button is let go:
 *
 *   1. a 100 Hz high-pass: breath and plosive rumble, which carry no words;
 *   2. the speech level, measured so that a click or a clap cannot move it:
 *      20 ms frame levels, the noise floor (10th percentile) and the top
 *      (95th), then the power mean of the frames clearly above the floor,
 *      each capped at the top;
 *   3. one gain for the whole clip that brings that level to a target, so
 *      the signal-to-noise ratio does not change, and nothing at all if no
 *      speech stands out from the floor;
 *   4. a look-ahead peak limiter so the gain never clips, a 50 ms fade in
 *      (against the room's echo of the press tone) and a 5 ms fade out.
 *
 * Deliberately not here: noise suppression, compression and AGC. All three
 * make Whisper-class transcribers worse at the signal-to-noise ratios this
 * microphone gives (DSP_REPORT.md, section 3).
 *
 * Step 1 and the frame energies need only the samples in order, so on the
 * device they run while the clip is recorded (cleanup_stream_feed() below),
 * and the release is left with the rest. cleanup_run() is the same code on a
 * whole clip at once.
 *
 * Pure, so it has a host test (test/host/test_cleanup.c). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CLEANUP_FRAME_MS 20

typedef struct {
    float target_dbfs;  /* where the speech level is brought to */
    float max_gain_db;  /* never more than this (a near-silent clip is not a roar) */
    float ceiling_dbfs; /* the limiter's ceiling */
    float highpass_hz;  /* 0: no high-pass */
} cleanup_params_t;

/* -24 dBFS speech, at most +40 dB, peaks at -1 dBFS, high-pass at 100 Hz. */
extern const cleanup_params_t CLEANUP_DEFAULTS;

typedef struct {
    bool speech;            /* speech stood out from the floor, so the gain was applied */
    float speech_dbfs;      /* its level before the gain; -120 with no speech */
    float noise_dbfs;       /* the floor: 10th percentile of the frame levels */
    float gain_db;          /* applied: 0 with no speech */
    uint32_t limited;       /* samples the limiter turned down */
    float max_reduction_db; /* by at most this much */
} cleanup_report_t;

/* Frames of scratch cleanup_run() needs for n samples at rate: two floats
 * each (allocate 2 * this many floats). */
size_t cleanup_frames(size_t n, uint32_t rate);

/* Cleans pcm in place. scratch holds at least 2 * cleanup_frames(n, rate)
 * floats; on the device it is PSRAM. Fills r and returns true; false if the
 * arguments are unusable (pcm then unchanged): a high-pass at or past half
 * the rate, a negative gain, a ceiling above full scale, or one the gain
 * would push below a single LSB.
 *
 * With no quiet at all in the clip (one unbroken phrase from the first sample
 * to the last), the floor cannot be told from the speech, and the clip is
 * left as it was. */
bool cleanup_run(int16_t *pcm, size_t n, uint32_t rate, const cleanup_params_t *p, float *scratch,
                 cleanup_report_t *r);

/* ---- The same, as the samples arrive ----
 *
 *   cleanup_stream_begin()   when the recording starts
 *   cleanup_stream_feed()    each run of samples as it is kept, in order:
 *                            high-passed in place, their frames measured
 *   cleanup_stream_finish()  once, on the clip as it ends up: the level,
 *                            the gain, the limiter and the fades
 *
 * The clip handed to finish may be shorter than what was fed (the BOOT
 * button's click comes off its end): the filter only looks back, so what was
 * fed after the clip's end changed nothing before it, and none of it counts.
 * The result is cleanup_run()'s on that clip, byte for byte and in every
 * report field (test/host/test_cleanup_equiv.c), whatever the runs' lengths.
 *
 * How that holds for the peak, the one figure a sample past the end could
 * move: the |sample|s of the last CLEANUP_RECENT fed are kept, so a clip up
 * to that much shorter than what was fed gets its own peak. A clip shorter
 * still gets a larger one, which at most sends it through the limiter with
 * nothing in it over the limit, and the limiter then writes what the plain
 * multiply would (cleanup.c, apply()). */

#define CLEANUP_RECENT 2048 /* samples: 128 ms at 16 kHz; the BOOT button's cut is about 60 */

typedef struct {
    float b0, b1, b2, a1, a2; /* the high-pass, normalised: a0 == 1 */
    float z1, z2;
} cleanup_biquad_t;

/* The fields are cleanup.c's; the caller owns the memory. */
typedef struct {
    cleanup_params_t p;
    uint32_t rate;
    bool ok;                  /* begun with usable arguments, not finished yet */
    cleanup_biquad_t q;
    size_t frame;             /* samples per frame */
    float per_frame;
    size_t fed, max_n;        /* samples fed; at most this many are */
    size_t in_frame;          /* of them, in the frame not finished yet */
    float sum;                /* its energy so far */
    float most;               /* the largest |filtered sample| fed */
    float settled;            /* ... of those fed before the last CLEANUP_RECENT */
    float *energy;            /* the scratch: each whole frame's mean square */
    float *recent;            /* |filtered sample| of the last CLEANUP_RECENT fed, or NULL */
} cleanup_stream_t;

/* Starts a clip of at most max_n samples. scratch holds at least
 * 2 * cleanup_frames(max_n, rate) floats, as for cleanup_run(). recent holds
 * CLEANUP_RECENT floats, or is NULL: a clip handed to finish shorter than what
 * was fed is then still exact, by apply()'s argument alone. False, and the
 * feeds then change nothing, for arguments cleanup_run() refuses. */
bool cleanup_stream_begin(cleanup_stream_t *s, uint32_t rate, const cleanup_params_t *p, float *scratch,
                          size_t max_n, float *recent);

/* The next k samples, high-passed in place. Past max_n in all: those are left
 * as they are, and not fed. */
void cleanup_stream_feed(cleanup_stream_t *s, int16_t *pcm, size_t k);

/* The clip: pcm[0..n), the first n samples fed, as feed left them (it may
 * have moved them since). Levels them in place, fills r, and returns true;
 * false (pcm unchanged) if the stream was not begun with usable arguments, is
 * finished already, or n is 0 or more than was fed. */
bool cleanup_stream_finish(cleanup_stream_t *s, int16_t *pcm, size_t n, cleanup_report_t *r);

/* The largest |filtered sample| among the first n fed, as finish takes it:
 * exactly, unless more than CLEANUP_RECENT were fed after them (or recent is
 * NULL and any were), and then something larger. For the tests. */
float cleanup_stream_peak(const cleanup_stream_t *s, size_t n);
