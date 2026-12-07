/* First-run setup over a SoftAP captive portal.
 *
 * The board raises a WPA2 access point, serves a form at any URL the phone
 * asks for, and writes what it gets to NVS. Pasting a 164-character API key
 * from a phone password manager is the only humane way to enter one; an
 * on-screen keyboard on a 368x448 panel is not. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "config_store.h"
#include "esp_err.h"

#define PROV_AP_SSID_CAP 24
#define PROV_AP_PASS_CAP 16

typedef struct {
    char ssid[PROV_AP_SSID_CAP]; /* e.g. "VocaKey-A1B2" */
    char pass[PROV_AP_PASS_CAP]; /* freshly random each boot */
    char url[24];                /* "http://192.168.4.1" */
} prov_info_t;

/* Brings up the AP, the DNS redirector, and the HTTP server. Fills *info with
 * what the setup screen must display. Posts EV_PROVISIONED once credentials
 * are saved. */
esp_err_t provisioning_start(prov_info_t *info);

/* Starts a scan for nearby networks, for the setup page's dropdown, on its own
 * task, and returns at once. Call it after the setup screen is painted, not from
 * provisioning_start. provisioning_stop() cancels a scan still running. */
void provisioning_scan(void);

/* Tears the portal down -- HTTP server, DNS task, SoftAP -- so the radio can
 * switch back to station mode in place, without a reboot (esp_restart() powers
 * this board off). Safe to call when nothing is running. */
void provisioning_stop(void);

/* The settings page on the home network, once the device has joined it: the
 * same form as setup, minus the network scan, behind the PIN below. The page
 * asks for the PIN before it shows anything, and the server checks it again
 * for every read (/unlock), save and erase. Idempotent, and a no-op while
 * setup's own portal is up. */
void provisioning_lan_start(void);

/* The LAN settings page's PIN, for the device's screen: the stored one, or a
 * fresh one drawn and stored if there is none. Being called means someone is
 * at the device, so it also lifts a lock left by wrong guesses. */
void provisioning_pin(char *out, size_t cap);

/* Replaces the PIN with a fresh one, stores it, and copies it out. */
void provisioning_new_pin(char *out, size_t cap);

/* The preferences set on the device itself (brightness, dimming, tones, the
 * Bluetooth switch), when the last save brought them: only a save from an
 * imported settings file does. The save stores the settings at once and
 * leaves these to the state machine, which applies a save once nothing is in
 * flight: it takes them here, once (true, and *out filled), and hands them to
 * the screens (ui_set_prefs), which own them. An erase drops them. */
bool provisioning_take_prefs(ui_prefs_t *out, uint32_t *erase_count);

/* The Bluetooth pairings the last save brought from a settings file, if any:
 * written into the Bluetooth stack's store now (ble_bonds_restore). For the
 * state machine, where it applies a save, as the preferences above. Returns
 * what came of it, for the screen, or NULL if there is nothing to say; *failed
 * says whether that is an error line rather than a status. Blocks for as long
 * as the store takes (a few NVS writes). An erase drops them, and so does a
 * Forget or an erase after the save (ble_bonds_cleared). */
const char *provisioning_restore_bonds(bool *failed);
