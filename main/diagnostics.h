/* A heartbeat that tells you which task died.
 *
 * A render task can wedge while every other task keeps running: the state
 * machine logs its transitions, the upload succeeds, HID types, and nothing
 * says "the screen stopped drawing thirty seconds ago".
 *
 * So: every task that can plausibly hang bumps a counter, and one low-priority
 * task prints whether those counters are moving. */
#pragma once

#include <stdint.h>

#include "esp_err.h"

/* Bumped from the UI's frame, the audio capture task, and the state machine. */
void diag_beat_ui(void);
void diag_beat_audio(void);
void diag_beat_sm(void);

/* Spawns the reporter. Call last, once everything else is up. */
esp_err_t diag_start(void);

/* Why the chip last started (core/resetwhy.h): found once, here, and never
 * read again. Call it straight after pmic_init(), which has the power chip's
 * part of the answer. To the log in full; the reporter's every line then
 * ends with it ("| reset: panic"), for whoever missed the start. */
void diag_reset_init(void);

/* The same for the About screen, a whole line in plain words ("Last restart:
 * power button"). A string that lasts; before diag_reset_init() it says
 * unknown. */
const char *diag_reset_phrase(void);

/* The firmware is about to restart into the bootloader because a computer
 * asked (hid_kbd_restart_to_bootloader()). Remembered across the restart, in
 * the power chip's spare byte (pmic_note()): esptool starts what it has
 * flashed with a reset that the chip reports as a power-on, and without this
 * the new firmware could not tell its own flash from one. */
void diag_note_update(void);
