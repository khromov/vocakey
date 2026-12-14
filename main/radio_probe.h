/* What the radios and the network stack do to the chip's sleep, counted: for
 * the A/B runs of the wake-up work (test/device/README.md, "The radios").
 *
 * Bring-up builds only (CONFIG_VOCAKEY_ENABLE_HID=n), where the console takes
 * commands; RADIO_PROBE is 0 in the shipping build, which compiles none of it
 * and links none of its wrappers (main/CMakeLists.txt). It changes nothing it
 * counts: the wrapped calls are passed on as they came. (Printing it reads
 * the Bluetooth link's channel map, one command to the controller.)
 *
 * `radio`, since the last `radio`:
 *   - Wi-Fi and Bluetooth, each: how often it switched the radio's front end
 *     on (ESP-IDF's esp_phy_enable(), its wake-ups), the share of the time it
 *     held it, and how those wake-ups were spaced and how long each lasted,
 *     in bands. For Bluetooth the spacing says what kind the wake-ups are: at
 *     the link's interval times (latency + 1) when every skip is taken, one
 *     interval apart when an event had to be tried again;
 *   - the Bluetooth link's parameters as they are now, what they come to in
 *     events a second, whether the controller may sleep (the keying hold,
 *     ble_kbd_keying()) and whether it does, or that it is shut down
 *     (Bluetooth switched off: the main crystal then stops in a light sleep);
 *   - Bluetooth's wake-ups that came at the very next connection event, in
 *     runs (radio_probe.c says how to read them), and the link's channel map;
 *   - packets from the Bluetooth host to the controller, each of which wakes
 *     it, and from the controller to the host;
 *   - Wi-Fi's power saving as the driver has it and as it was asked for, and
 *     the listen interval the access point was told (its beacon interval and
 *     DTIM period are in the driver's own line at each connect, `wifi:AP's
 *     beacon interval = ..., DTIM period = ...`);
 *   - lwIP's TCP connections by state: an active one or one in TIME_WAIT
 *     keeps its 250 ms timer running;
 *   - I2C transfers.
 * `radio ps 0|1`: the quiet's fewer beacons switched off (every beacon, as
 * when not quiet) or on again, until the next restart: for an A/B in one
 * boot. Another interval is another build
 * (CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS): it is told to the access point when
 * the device joins.
 * `radio ble 0|1`: Bluetooth switched off or on as the switch in the settings
 * does it (the stack shut down, or brought up again), with nothing stored and
 * the settings' own switch left where it was: for measuring the board with
 * and without it in one boot, and for switching it many times over. It
 * waits for the work, 5 s at most. Several digits are several switches 20 ms
 * apart (`radio ble 10`: on, and off again on its heels).
 * `radio ble fail STARTS [STOPS]`: that many of the next starts and stops
 * fail with nothing changed, to see the retries and what the screens say. */
#pragma once

#include "sdkconfig.h"

#define RADIO_PROBE (!CONFIG_VOCAKEY_ENABLE_HID)

#ifdef __cplusplus
extern "C" {
#endif

#if RADIO_PROBE
void radio_probe_command(const char *args);
#endif

#ifdef __cplusplus
}
#endif
