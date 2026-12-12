/* The chip asleep while the screen is dark: ESP-IDF's automatic light sleep,
 * and what decides when it may happen.
 *
 * Light sleep stops the CPUs and most clocks between the moments something
 * needs them. Wi-Fi and Bluetooth stay connected (each wakes the chip for its
 * own beacons and events), memory stays, and a wake takes about a
 * millisecond. ESP-IDF sleeps by itself whenever no task is due for 8 ms and
 * nobody holds a power-management lock; this file holds one, and lets go of
 * it only when core/sleepgate.h says so: "Battery saver" switched on, the
 * screen dark, no computer on the USB cable, no button down.
 *
 * Battery saver is the owner's setting (app_config_t.battery_saver), off by
 * default. Off, the lock is never let go and it is never quiet: no sleep, no
 * loop slowed, no pin armed by its level, and the firmware runs as it did
 * before it could sleep.
 *
 * The same decision, without the button, is "quiet": for as long as it holds
 * the firmware's own loops stop polling (each is told through a call below)
 * and the two pins that must end a sleep are armed, BOOT and the touch chip's
 * interrupt. PWR has no pin: the power chip is asked five times a second
 * (QUIET_GRID_MS).
 *
 * Every wait by the clock that is left while it is quiet ends on one grid
 * (core/quietgrid.h), the tick count's multiples of QUIET_GRID_MS: the look
 * at the power chip at every one of them, the state machine's tick at every
 * other, the dark screen's frame, the UI worker and Automatic rotation at
 * each whole second, the diagnostics line every fifth second. So the
 * firmware's own timers wake the chip five times a second and no more,
 * whichever tasks are due.
 *
 * The CPU's clock stays Halo's to switch (components/halo/shim): ESP-IDF's
 * power management is configured with one frequency for every mode, so it
 * never changes the clock itself and only puts the chip to sleep.
 *
 * What is told, and from where:
 *   - the state machine, at the start and whenever it applies the stored
 *     settings (a save from the settings page, the switch on the device):
 *     Battery saver;
 *   - the frame task, every frame: whether the screen is dark (ui_power.h);
 *   - the state machine's tick, twice a second: the USB cable (power, and
 *     whether a computer has the keyboard). Also what notices that the wait
 *     after new power is over. TinyUSB tells of a computer on the bus itself,
 *     the moment it shows (sleep_gate_usb_seen());
 *   - the button task and BOOT's interrupt: a button is being dealt with.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The quiet's grid: the longest a press of PWR waits to be noticed, and what
 * every other period of a quiet wait is a multiple of. */
#define QUIET_GRID_MS 200

/* Once, early in app_main: power management configured, the lock made and
 * held. Nothing sleeps until Battery saver is said to be on, and the screen
 * then goes dark. */
esp_err_t sleep_gate_init(void);

/* "Battery saver" as it is stored (app_config_t.battery_saver): on, the chip
 * may sleep while the rest allows; off, never. It applies at once, with no
 * restart: switched off in the dark, the chip is awake and the loops poll
 * again when this returns. From a task. */
void sleep_gate_saver(bool on);

/* The screen is dark (the panel asleep), or no longer. Returns at once when
 * nothing changed. */
void sleep_gate_dark(bool dark);

/* The USB cable: power on it as the power chip last read, and whether a
 * computer has the keyboard (core/sleepgate.h says what that means, and that
 * it is the caller's to stop believing). Call it again while nothing changes:
 * the waits after new power and after a computer showed on the bus are seen
 * to run out from here. */
void sleep_gate_usb(bool power, bool host);

/* A computer has just shown on the bus. `talked`: a request, or the keyboard
 * configured or let go of; false: only a reset of the bus, which is believed
 * once (core/sleepgate.h). The chip is awake from this call on, for the few
 * seconds an enumeration takes and for as long as each next call renews
 * them. From an interrupt handler or a task (TinyUSB's, hid_kbd.c). */
void sleep_gate_usb_seen(bool talked);

/* A hardware button is down or being debounced, or its press is still being
 * acted on: no sleep meanwhile. The first from BOOT's interrupt handler, the
 * second from the button task. */
void sleep_gate_hold_from_isr(void);
void sleep_gate_hold(bool held);

/* It is quiet now: whoever waits by the clock waits for the grid. A look
 * with no lock, for the two tasks that nobody tells of the quiet (the state
 * machine, the diagnostics line): a wait of theirs begun just before it
 * changes is of the old kind and runs out as it was, 0.5 s into the quiet at
 * most for the one, and for the other 0.4 s out of it, sooner than the 0.5 s
 * of any other time; the diagnostics line's five seconds matter to nobody. */
bool sleep_gate_is_quiet(void);

/* How much the chip has slept since the start: naps taken, and their sum. */
void sleep_gate_stats(uint32_t *naps, uint64_t *asleep_us);

#if !CONFIG_VOCAKEY_ENABLE_HID
/* A bring-up build's console (`sleep`, ui.cpp): what the gate says and why,
 * the counters, ESP-IDF's own lock table, Battery saver for the gate alone
 * (nothing stored), and a window in which the console's own cable is taken
 * for a charger's, to measure the sleep with it attached (the console's port
 * is silent for that long). Outside that window a bring-up build on a cable
 * never sleeps (hid_kbd_usb_host()). */
void sleep_gate_command(const char *args);
#endif

#ifdef __cplusplus
}
#endif
