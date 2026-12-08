/* Short confirmation tones through the ES8311 and the NS4150B amplifier.
 *
 * The board has no haptic motor -- no LRA, no ERM, no DRV2605 -- so a click is
 * the only way to confirm a press without the user looking at the screen,
 * which is the whole point when the thing is held up to your mouth.
 *
 * The tones are rendered at AUDIO_SAMPLE_RATE, the one rate board.c runs the
 * shared I2S pair at (the speaker and the microphone share its clocks). A tone
 * rendered at any other rate would play back at the wrong pitch. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Duration of the press tone. */
#define BEEP_PRESS_MS 34

/* The volume a fresh device starts at, in percent. */
#define BEEP_DEFAULT_VOLUME 65

typedef enum {
    BEEP_PRESS,   /* rising, bright: recording started */
    BEEP_RELEASE, /* falling, softer: recording stopped */
    BEEP_ERROR,   /* low double blip */
} beep_t;

/* Opens the speaker codec. Must run AFTER audio_capture_start(): both open the
 * same ES8311, each through its own codec instance, and microphone first is
 * the order this board has always been brought up in. Never fatal: on failure
 * the device simply stays silent. */
esp_err_t beeper_init(void);

/* Returns immediately; the tone plays on the beeper task. Safe from any task,
 * the UI's included. Does nothing while the volume is 0. While the screen is
 * dark the audio path is asleep (audio_capture.h): the beeper task wakes it
 * for the tone, which then plays about 5 ms later than under a lit screen. */
void beeper_play(beep_t tone);

/* 0..100 (clamped); 0 mutes. Safe from any task, and before beeper_init(),
 * which then starts at this volume. Lands before the next tone. */
void beeper_set_volume(int percent);

/* The speaker came up. */
bool beeper_available(void);

/* The speaker came up and is not muted: beeper_play() makes a sound. */
bool beeper_audible(void);

/* No tone is waiting to play or still sounding (the window below is over):
 * the audio path may sleep. A tone that has been asked for is not quiet until
 * it has played and died away, or been dropped: that is what holds the path
 * up under it. */
bool beeper_quiet(void);

/* When the speaker sounds, on the esp_timer clock: from the moment the latest
 * tone was asked for (earlier tones it overlapped included) until it has
 * played out and rung down. until_us is INT64_MAX while a tone is still
 * waiting to play, and below from_us if the window holds no tone at all.
 * The recorder keeps what the microphone takes in this window out of the
 * clip; see core/tonegate.h. Both 0 before the first tone. */
void beeper_window(int64_t *from_us, int64_t *until_us);

#ifdef __cplusplus
}
#endif
