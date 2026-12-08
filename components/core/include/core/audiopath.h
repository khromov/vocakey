/* Whether the audio path (the codec, I2S, the capture task's reads) should be
 * up, and what a clip may keep after it has come up.
 *
 * While the screen is lit or dimmed the path is up all the time: the level
 * meter is on the screen. Dark, nobody sees the meter, and the path sleeps
 * until something wants it: a recording, or a tone. The capture task asks
 * before every read (main/audio_capture.c), and does what the answer says.
 *
 * Pure, so the table has a host test (test/host/test_audiopath.c). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool dark;      /* the screen is dark (the panel asleep) */
    bool recording; /* a recording is under way */
    bool tone;      /* a tone is waiting to play or still sounding */
} audiopath_want_t;

typedef enum {
    AUDIOPATH_READ,  /* up, and wanted: read the microphone */
    AUDIOPATH_SLEEP, /* up, and nothing wants it: put it to sleep */
    AUDIOPATH_WAKE,  /* asleep, and wanted: wake it (and try again later if that fails) */
    AUDIOPATH_WAIT,  /* asleep, and nothing wants it: wait until something does */
} audiopath_do_t;

/* Nothing wants the path: the screen is dark, nothing records and no tone is
 * waiting or sounding. */
bool audiopath_idle(const audiopath_want_t *w);

/* What to do now, with the path up or asleep. A wake that failed leaves it
 * asleep, so the answer is AUDIOPATH_WAKE again for as long as it is wanted,
 * and AUDIOPATH_WAIT once it is not. */
audiopath_do_t audiopath_next(bool up, const audiopath_want_t *w);

/* From when a recording may keep what the microphone takes: from when it
 * began, but not before the ADC has settled after a wake. adc_on_us: when the
 * ADC was last powered up (0: not since boot). settle_us: how long its first
 * samples are it coming up, not sound. */
int64_t audiopath_keep_from_us(int64_t began_us, int64_t adc_on_us, int64_t settle_us);
