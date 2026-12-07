/* The device's name, "VocaKey-A1B2": "VocaKey-" and the last two bytes of
 * its Wi-Fi access point's MAC address, in upper-case hex. One name for both
 * places a person looks for the device: the setup hotspot's network
 * (provisioning.c) and the Bluetooth keyboard in the computer's list
 * (ble_kbd.c), which the device's Bluetooth screen and the settings page show.
 * The same board has the same name at every boot.
 *
 * Only the formatting is here; which MAC address it comes from is
 * net_device_name()'s (main/net_wifi.h), the one place that reads it. Pure. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define DEVNAME_PREFIX "VocaKey-"
#define DEVNAME_LEN    (sizeof(DEVNAME_PREFIX) - 1 + 4) /* 12 */
#define DEVNAME_CAP    (DEVNAME_LEN + 1)

/* Writes the name made from mac[4] and mac[5] into out and returns its
 * length, DEVNAME_LEN. With cap under DEVNAME_CAP it writes no part of a name,
 * only "" (if cap is not 0), and returns 0. */
size_t devname_format(const uint8_t mac[6], char *out, size_t cap);
