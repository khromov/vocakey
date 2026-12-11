/* The screen.
 *
 * The display, the touch chip and every pixel belong to Halo (components/halo),
 * and Halo is single-threaded: only its frame task may touch what is drawn.
 * So nothing below draws. Each function writes a small model under a lock and
 * returns at once; the frame task reads the model once a frame and the screens
 * (main/ui/) follow it. Every function is safe from any task, none from an
 * interrupt. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* The screens are C++ (main/ui/ui.cpp); everything else here is C. */
#ifdef __cplusplus
extern "C" {
#endif

#include "core/sm.h"
#include "provisioning.h"

/* Starts Halo: the I2C bus, the IO expander, the panel, the touch chip and
 * the frame task. Blocks until the first of those are up (under a second).
 *
 * Must be the first thing to touch the hardware: Halo creates the I2C bus the
 * PMIC, the codec and the accelerometer are on (board_i2c_bus()), and on its
 * way up it switches the AXP2101's LDOs off -- so pmic_init() has to run after
 * this to put the microphone's rail back.
 *
 * ESP_FAIL means Halo refused to start (it does that for one start after two
 * crash resets in a row): there is then no screen and no I2C bus. */
esp_err_t ui_init(void);

void ui_set_state(app_state_t state);
void ui_set_level(int percent);     /* live mic level, 0..100 */

/* The clip being recorded: its length so far. */
void ui_set_clip(uint32_t ms, int peak);

/* BOOT or PWR was pressed: it counts as activity, and lights a dimmed screen.
 * On a dimmed screen it wakes the frame task, which then runs ahead of the
 * caller for most of a millisecond: call it after what the press must do at
 * once (its tone, its event). */
void ui_note_hw_button(void);

/* A press of BOOT (boot = true) or PWR, offered to the menus: true if it is
 * theirs, and then it is handed over, and the caller does nothing else with it
 * (no dictation, no Send, no Undo, no tone). It is theirs while a menu is open:
 * a screen over the main one (Settings and what it opens, Phrases), the setup
 * screen, or the question a computer's request to flash raises. While the
 * first screen closes back to the main one, or the question fades out after
 * its answer, only the bottom button's still is
 * (core/menukey.h, which also says what a press does there). Which of the two
 * is on top is taken as the picture is turned now. False while there is no
 * screen, or its frames have stopped. The frame task acts on it at its next
 * frame, and that frame lights the screen (no ui_note_hw_button for it). The
 * button task calls it for BOOT; a PWR tap goes through ui_pwr_event, which
 * calls it. Safe from any task. */
bool ui_menu_take(bool boot);

/* The CPU back at 240 MHz now. While the screen is dimmed or dark it runs at
 * 80 (ui/ui_power.h), and the frame task puts it back when the screen lights,
 * a frame later; BOOT and PWR call this first, so that their tone, the
 * recording and the typing never run at a third of the speed. About 0.12 ms
 * (the core's voltage is raised first and settles); nothing when the clock is
 * already at 240. */
void ui_full_speed(void);

void ui_set_wifi(bool connected);
void ui_set_usb(bool connected);

/* Bluetooth: 0 = off / no host, 1 = pairing open, 2 = a paired host connected
 * (ble_kbd_status_t's values). */
void ui_set_ble(int status);

/* Turns the picture and the touch screen upside down. It lands on the next
 * frame. */
void ui_set_flip(bool flipped);

/* At least one dictation has been typed since the last Send and can still be
 * Sent or Undone. Lights the Undo and Send buttons; they are dimmed and inert
 * otherwise. */
void ui_set_pending(bool pending);

/* Transient, low-stakes: "No speech detected". Shown under the state. */
void ui_set_status(const char *text);

/* Something went wrong and the user needs to be able to read it. Shown in
 * place of the status, in the warning colour, until the next recording starts
 * -- so an error cannot flash past while you are looking away. */
void ui_set_error(const char *text);

void ui_clear_msg(void);

/* Opens the Bluetooth screen over whatever is open, unless it is what is open:
 * the place where a computer is paired. For a press that could not start a
 * dictation because there is no computer to type into (app_sm.c). */
void ui_show_bluetooth(void);

/* The Bluetooth switch, thrown from somewhere other than its own screen (the
 * settings page): the same as a tap on it there, stored and applied. Nothing
 * happens in demo mode. */
void ui_set_bluetooth(bool on);

/* All the preferences set on the device itself at once, from somewhere else (a
 * settings file imported on the settings page): stored, and taken as if each
 * had been set on its screen. erase_count is config_erase_count() as the save
 * that brought them found it: if the store has been erased since, they are of
 * the device as it was, and dropped. Nothing happens in demo mode. */
void ui_set_prefs(const ui_prefs_t *prefs, uint32_t erase_count);

/* The stored phrases changed (a save from the settings page): the Phrases
 * screen reads them again. */
void ui_phrases_changed(void);

/* The stored settings were applied again (the state machine, after a save
 * from the settings page or from the device): the screens' copy of them is
 * read again now, so that a Settings screen left open through a save from
 * the page, dark or lit, shows what is stored, and a tap on one of its
 * switches starts from that. */
void ui_settings_changed(void);

/* The computer asked over the keyboard's console to restart into the
 * bootloader, to flash it (core/updreq.h, tools/flash.sh). The screen asks the
 * person at the device, over whatever is open, and lights if it was dark;
 * only their tap restarts it (hid_kbd_restart_to_bootloader). Unanswered, the
 * question goes away after half a minute. */
void ui_ask_update(void);

/* Covers everything with the setup screen: how to reach the portal. */
void ui_show_setup(const prov_info_t *info, bool can_exit);

/* Uncovers what was there before the setup screen, without a reboot. */
void ui_show_main(void);

/* The PWR key, which Halo reads from the AXP2101 along with the battery: what
 * happened since the last call. A short press is reported after release; a
 * long one after a second, while still held. Holding on powers the board off
 * at four seconds, which is the PMIC's own doing (pmic.h has both times), and
 * from the long press until the key is let go the screen counts down to it
 * (ui/ui_off.h): this call is also what feeds that countdown, so it must keep
 * being made. One caller only: the button task.
 *
 * A short press that is a menu's (ui_menu_take) is handed to it here, once,
 * and reported as UI_PWR_MENU instead of UI_PWR_CLICK, so that it can never
 * also be an Undo. In demo mode too, where the click itself is dropped: a
 * menu's press leaves nothing on the board. */
#define UI_PWR_CLICK (1u << 0)
#define UI_PWR_LONG  (1u << 1)
#define UI_PWR_MENU  (1u << 4)
/* Held so close to the power-off that the board is about to go: time to leave
 * the network (net_wifi_leave()), once per hold. Then, once that hold has
 * ended with the board still on (let go at the last moment, or the chip did
 * not switch off after all): UI_PWR_STAY, time to rejoin. */
#define UI_PWR_LEAVE (1u << 2)
#define UI_PWR_STAY  (1u << 3)
uint8_t ui_pwr_event(void);

/* The task to wake (xTaskNotifyGive) whenever ui_pwr_event() has something
 * new to say, so that its one caller need not ask on a timer. The button
 * task, as it starts. */
void ui_pwr_notify(TaskHandle_t task);

/* The board is quiet (sleep_gate.h: Battery saver on, the screen dark, no
 * computer on USB), or no longer. Quiet, what the screen's side does by the
 * clock is spaced out so that the chip can sleep in between:
 *   - the dark screen's frames, a second apart instead of 15 a second.
 *     Whatever lights the screen wakes the frame task itself, as it always
 *     did (halo_frame_wake);
 *   - the looks at the power chip for PWR, five a second instead of eight:
 *     the longest a press of PWR waits to be noticed is 200 ms (it was 120);
 *   - the UI worker, which waits for a job instead of waking every 5 ms;
 * each of these on the quiet's one grid (sleep_gate.h), and the touch chip's
 * interrupt line wakes the chip from its sleep. What only a lit screen shows
 * is not read meanwhile: the battery (five registers every two seconds, and
 * a frame for each new reading), and the worker's look at the network and
 * the Bluetooth store. Both are read again as the quiet ends, the battery
 * before this returns. From any task, one at a time (sleep_gate.c). */
void ui_quiet(bool quiet);

/* A pin ended a light sleep, or the chip refused one, and BOOT is not down:
 * the touch chip's report is read now (its pulse may be over before the
 * interrupt can be taken). With interrupts off, from sleep_gate.c's callback;
 * it asks Halo only, and reads none of the screens' own statics. */
void ui_touch_woke(void);

/* A light sleep is over, whatever ended it: the power chip is asked about PWR
 * now, if it was last asked 100 ms ago or more, instead of at a wake-up of
 * its own (CONFIG_VOCAKEY_QUIET_RIDE). As ui_touch_woke(). */
void ui_pwr_woke(void);

#ifdef __cplusplus
}
#endif
