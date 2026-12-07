/* Wi-Fi: the station, and the radio setup that provisioning shares with it;
 * and the device's name, which comes from the access point's MAC address.
 *
 * There is no clock sync. TLS here ignores certificate dates
 * (CONFIG_MBEDTLS_HAVE_TIME_DATE is off, ESP-IDF's default), so HTTPS works
 * with the clock still reading 1970, and nothing else needs the time of day. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config_store.h"
#include "core/devname.h"
#include "esp_err.h"

/* netif, the default event loop, and esp_wifi_init(). Must run after NVS is up
 * (app_main does that first) and before either net_wifi_sta_connect() or
 * provisioning_start(), which choose the radio mode between them. */
esp_err_t net_init_common(void);

/* Creates the station netif once. Provisioning needs it to scan; connecting
 * needs it to associate. Idempotent. */
void net_wifi_ensure_sta_netif(void);

/* Resets the STA run-state so the next net_wifi_sta_connect() does a full start.
 * Provisioning calls this when it stops the radio to raise its setup AP. */
void net_wifi_sta_forget(void);

/* Cap Wi-Fi TX power to keep association bursts from browning out the board.
 * Call once right after esp_wifi_start(). */
void net_wifi_limit_tx_power(void);

/* Associates using stored credentials. Posts EV_WIFI_UP on success; a
 * disconnect posts EV_WIFI_DOWN and the state machine owns the retry policy. */
esp_err_t net_wifi_sta_connect(const app_config_t *cfg);

/* Stops the station so the next net_wifi_sta_connect() joins with new
 * credentials. The disconnect this causes is deliberate and posts nothing. */
void net_wifi_sta_stop(void);

/* PWR held to switch the board off, half a second before the power chip does:
 * leave the network cleanly, so that the access point does not refuse the
 * next power-on's association (net_wifi.c). The state machine sees the network
 * go (EV_WIFI_DOWN), and nothing rejoins meanwhile. If the board is still on
 * when the hold ends, net_wifi_stay() rejoins, as the state machine's retry.
 * Both: the button task. */
void net_wifi_leave(void);
void net_wifi_stay(void);

/* The network we are on and our address on it, for the Wi-Fi screen. False
 * while not associated with an address. */
bool net_wifi_sta_info(char *ssid, size_t ssid_cap, char *ip, size_t ip_cap);

/* The device's name, "VocaKey-A1B2" (core/devname.h), from the Wi-Fi access
 * point's MAC address: the setup hotspot's SSID and the Bluetooth keyboard's
 * name. Every place that shows or sends either takes it from here, so the two
 * cannot come apart (the Bluetooth address is another one, base MAC + 2: its
 * last bytes would make a different name). cap at least DEVNAME_CAP; less
 * gives "". Reads eFuse, never flash, and needs no Wi-Fi driver: any task,
 * any time after boot. */
void net_device_name(char *out, size_t cap);

uint32_t net_wifi_retries(void);

/* The last attempt ended with the access point refusing the association
 * (ASSOC_FAIL), and the retry that skips the driver's penalty for it has not
 * been spent since the last address: a retry now is quick, and wanted at once
 * (net_wifi.c says why). */
bool net_wifi_refused(void);
