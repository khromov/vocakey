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
 *     ble_kbd_keying()) and whether it does;
 *   - Bluetooth's wake-ups that came at the very next connection event, in
 *     runs (radio_probe.c says how to read them), and the link's channel map;
 *   - packets from the Bluetooth host to the controller, each of which wakes
 *     it, and from the controller to the host;
 *   - Wi-Fi's power saving as the driver has it and as it was asked for, the
 *     listen interval the access point was told (its beacon interval and
 *     DTIM period are in the driver's own line at each connect, `wifi:AP's
 *     beacon interval = ..., DTIM period = ...`), and whether that number
 *     was given up on this network (core/listen.h);
 *   - lwIP's TCP connections by state: an active one or one in TIME_WAIT
 *     keeps its 250 ms timer running;
 *   - I2C transfers.
 * `radio ps 0|1`: the quiet's fewer beacons switched off (every beacon, as
 * when not quiet) or on again, until the next restart: for an A/B in one
 * boot.
 * `radio quiet 0|1`: Wi-Fi's power saving as in the quiet, with the chip
 * awake and the console alive: for what the quiet's Wi-Fi does to a request
 * from the network or to an upload, which a `sleep window` cannot show.
 * `radio listen N`: another listen interval than the build's
 * (CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS), 0 to 16, until the next restart. It
 * is told to the access point when the device joins, so the device leaves
 * the network and joins again: a few seconds without Wi-Fi. Said only while
 * Battery saver is on (`sleep saver 1`), as in a shipping build.
 * `radio drop`: the device leaves the network, counted as a link lost while
 * it listened that far apart; the third gives the long interval up
 * (core/listen.h), and `radio listen N` takes it up again. */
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
