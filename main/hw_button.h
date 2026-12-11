/* The two hardware buttons, so the device works without the touch screen.
 *
 * BOOT (GPIO0) is hold-to-talk: hold to record, release to transcribe and
 * type, exactly like the on-screen button. Once a dictation has been typed
 * and is waiting, a TAP of BOOT sends it (the configured Send key), and
 * holding BOOT dictates another phrase after it instead. GPIO0 is only a
 * strapping pin at reset; holding BOOT while the board RESETS still enters
 * download mode, which is how reflashing works.
 *
 * PWR undoes: each tap backspaces one dictation, the newest first, back as far
 * as the last Send. PWR belongs to the AXP2101, not to a GPIO; the display
 * engine polls the PMIC's latched flags along with the battery and hands the
 * taps over (ui_pwr_event). It cannot be hold-to-talk: holding it powers the
 * board off, and a dictation can run for minutes.
 *
 * While a menu is open (ui_menu_take: Settings and what it opens, Phrases,
 * the setup screen, the question a computer's request to flash raises), the
 * two are the menu's instead (core/menukey.h). Upright, BOOT is the top one
 * and PWR the bottom one; turned upside down, the other way round. The bottom
 * one goes back a screen (Not now on the question, Back on the setup screen);
 * the top one does nothing there. They play no tone in a menu: what they do
 * shows on the screen.
 *
 * Either button also brings a dimmed screen back to full brightness; the
 * tones are the confirmation when nobody is looking at it. With a menu open,
 * a press on a dimming, dimmed or dark screen does only that. */
#pragma once

#include "esp_err.h"

esp_err_t hw_button_start(void);

/* The board is quiet (sleep_gate.h), or no longer. Quiet, BOOT is not polled
 * while it is up: its interrupt wakes the task, and the chip if it sleeps.
 * From any task. */
void hw_button_quiet(bool quiet);
