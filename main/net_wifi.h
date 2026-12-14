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

/* Wi-Fi's power saving has one owner, net_wifi.c, and two askers
 * (core/sleepgate.h has the rule, sleepgate_wifi()):
 *
 *   - an upload (stt_client.c): no power saving while it runs. From the
 *     upload's task; applied before this returns.
 *   - the quiet (sleep_gate.c): the station listens to one beacon in
 *     CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS instead of every one, which is what
 *     it does the rest of the time (one in 3 on a network that showed it
 *     cannot take a longer number: core/listen.h). From any task, Halo's
 *     frame task included: it only notes what was asked. net_wifi_ps_sync()
 *     applies it, from a task that may wait for the Wi-Fi task (the UI
 *     worker, at every pass of its loop; ui_quiet() wakes it). When it
 *     ends, the station announces its address (a gratuitous ARP): a
 *     computer that asked for it in vain meanwhile has it at once.
 *   - the settings page (provisioning.c): a request has just come in. For
 *     NET_WIFI_PAGE_S from the last one the station listens to every beacon,
 *     quiet or not: the access point held that first packet for up to the
 *     quiet's listen interval, and should not hold each of the page's next
 *     ones as long. Every request that reaches one of the server's
 *     handlers counts, before the PIN too, so whoever on the network asks
 *     the server something every half minute keeps the station at every
 *     beacon, which is where it was before any of this. A connection that
 *     sends no request does not count, nor one the server turns away before
 *     any handler (malformed, or too long). From the server's task; applied
 *     before this returns. The worker's passes see it run out.
 *
 * The upload wins. With no upload and no quiet, nothing is ever asked of the
 * driver and its power saving is ESP-IDF's default, as before any of this. */
#define NET_WIFI_PAGE_S 30
void net_wifi_ps_upload(bool on);
void net_wifi_ps_quiet(bool on);
void net_wifi_ps_page(void);
void net_wifi_ps_sync(void);

/* The listen interval (core/listen.h): the number the access point is told
 * when the station joins, which is the number the quiet sleeps by.
 * CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS while Battery saver is on, and
 * ESP-IDF's own 3 while it is off, since there is then no quiet to listen
 * that far apart in: sleep_gate.c says which, from any task. Switched on
 * with a link that said 3, the station leaves the network at the next
 * quiet's start (net_wifi_ps_sync()) and the state machine joins it again,
 * which says the long number: a few seconds without Wi-Fi, when the screen
 * is dark and nothing uploads. Switched off, the link keeps its number,
 * which nothing sleeps by then. */
void net_wifi_listen_saver(bool on);

#if !CONFIG_VOCAKEY_ENABLE_HID
/* A bring-up build's `radio` (radio_probe.h): the power saving as the driver
 * has it (wifi_ps_type_t, -1 if it did not say) and as this file last set
 * it; the listen interval the access point was told at the association,
 * which is the one the quiet listens at, and the one wanted; whether `radio
 * ps 0` has the quiet at every beacon; and what core/listen.h holds against
 * the wanted one on this network. Then, each until the next restart:
 *   - `radio ps 0|1`: the quiet's part switched off or on again. Nothing
 *     rejoins.
 *   - `radio quiet 0|1`: Wi-Fi's power saving as in the quiet, whatever the
 *     gate says: with the chip awake and the console alive, which a real
 *     quiet (`sleep window`) never is. `quiet` in the probe is then true.
 *   - `radio listen N`: another listen interval (0 to 16, as
 *     CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS). The station leaves and the state
 *     machine rejoins it, which tells the access point; nothing is held
 *     against the new number. The error, if the station could not leave.
 *   - `radio drop`: the station leaves, and core/listen.h counts it as a
 *     link lost while listening that far apart, whatever the driver was
 *     doing: the way to see the fallback without an access point that
 *     misbehaves. ESP_ERR_INVALID_STATE if there was no link. */
typedef struct {
    int ps;
    bool upload, quiet, page, coex, every, gave_up, trying, saver;
    unsigned listen_assoc, listen_want, fails, drops;
} net_wifi_probe_t;
void net_wifi_probe(net_wifi_probe_t *out);
void net_wifi_ps_listen(bool on);
void net_wifi_ps_as_quiet(bool on);
esp_err_t net_wifi_listen_set(unsigned beacons);
esp_err_t net_wifi_listen_drop(void);
#endif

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
