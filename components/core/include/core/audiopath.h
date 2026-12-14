/* Whether the audio path (the codec, I2S, the capture task's reads) should be
 * up, whether the speaker's amplifier sleeps with it, and what a clip may keep
 * after it has come up.
 *
 * While the screen is lit or dimmed the path is up all the time: the level
 * meter is on the screen. Dark, nobody sees the meter, and the path sleeps
 * until something wants it: a recording, or a tone. The capture task asks
 * before every read (main/audio_capture.c), and does what the answer says.
 *
 * The amplifier (NS4150B) takes 160 ms from its enable to its first sound, so
 * asleep it holds back the first tone, and with it the recording that starts
 * when that tone has died away (core/tonegate.h). It sleeps with the path only
 * while the board is quiet (core/sleepgate.h: Battery saver on, the screen
 * dark, no computer on USB), where its 3-4 mA are a part of what the battery
 * gives worth saving. Anywhere else it stays on, and the first tone is as
 * prompt as ever: with Battery saver off, or with a computer on the cable,
 * which powers the board itself.
 *
 * Pure, so the table has a host test (test/host/test_audiopath.c). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool dark;      /* the screen is dark (the panel asleep) */
    bool recording; /* a recording is under way */
    bool tone;      /* a tone is waiting to play or still sounding */
    bool quiet;     /* the board is quiet (core/sleepgate.h): the amplifier may sleep with the path */
} audiopath_want_t;

typedef enum {
    AUDIOPATH_READ,  /* up, and wanted: read the microphone */
    AUDIOPATH_SLEEP, /* up, and nothing wants it: put it to sleep, the amplifier too if audiopath_amp_off() */
    AUDIOPATH_WAKE,  /* asleep, and wanted: wake it, the amplifier too (and try again later if that fails) */
    AUDIOPATH_WAIT,  /* asleep, and nothing wants it: wait until something does */
    AUDIOPATH_AMP,   /* asleep, nothing wants it, and the amplifier is not as audiopath_amp_off() says: switch it */
} audiopath_do_t;

/* Nothing wants the path: the screen is dark, nothing records and no tone is
 * waiting or sounding. */
bool audiopath_idle(const audiopath_want_t *w);

/* Whether the amplifier is to be off while the path sleeps: only in the
 * quiet. Up, the path always has it on. */
bool audiopath_amp_off(const audiopath_want_t *w);

/* What to do now, with the path up or asleep, and the amplifier on or off.
 * A wake that failed leaves the path asleep, so the answer is AUDIOPATH_WAKE
 * again for as long as it is wanted, and AUDIOPATH_WAIT (or AUDIOPATH_AMP)
 * once it is not. While the path sleeps the quiet can begin or end, a
 * computer plugged in or let go of: the amplifier then follows by itself,
 * started again before anything asks for a tone. */
audiopath_do_t audiopath_next(bool up, bool amp_on, const audiopath_want_t *w);

/* From when a recording may keep what the microphone takes: from when it
 * began, but not before the ADC has settled after a wake. adc_on_us: when the
 * ADC was last powered up (0: not since boot). settle_us: how long its first
 * samples are it coming up, not sound. */
int64_t audiopath_keep_from_us(int64_t began_us, int64_t adc_on_us, int64_t settle_us);
