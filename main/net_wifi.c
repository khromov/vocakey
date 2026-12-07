#include "net_wifi.h"

#include <stdio.h>
#include <string.h>

#include "app_sm.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "nvs_flash.h"
#include "ui.h"

static const char *TAG = "net";

/* Wi-Fi max TX power, in 0.25 dBm units. The default is 80 (20 dBm); at that
 * level a TX burst -- the AP handshake when a phone joins for setup, or the
 * association in normal use -- draws a current spike that dips VDD far enough to
 * trip the AXP2101 and reset (or latch off) the board. 52 = 13 dBm is ~1/5 the
 * RF power and current, still ample for a home router or an adjacent phone.
 * This is the single biggest lever against the setup-time brownout. */
#define WIFI_MAX_TX_QDBM 52

static uint32_t s_retries;
static bool s_sta_started;
static bool s_sta_netif;
/* Provisioning brings the STA interface up purely to scan. Without this guard
 * the STA_START handler would try to associate with credentials we do not have
 * yet, and hammer the retry ladder while the user is still typing them in. */
static bool s_want_connect;

/* A board that went away without a word (a reset, a crash, the power cut) is
 * still associated as far as the access point knows, until the AP gives up
 * on it (about 5 minutes on the one this was measured with). With Protected
 * Management Frames, which ESP-IDF always offers and a WPA2 network that
 * offers them too then uses, the AP must not drop that association on an
 * unprotected request: it answers the new one "refused temporarily, come back
 * in 1100 TU" (status 30) and asks the old one, protected, whether it is
 * still there (an SA Query). Nobody answers; the AP drops the station -- its
 * new authentication too -- and when the driver comes back after the given
 * time with only the association request, the AP deauthenticates it (reason
 * 9, not authenticated). The driver reports ASSOC_FAIL and puts the AP on its
 * blacklist, so the retry that follows scans the other 13 channels for
 * another AP of that name (4.6 s) before it takes this one after all. There
 * is no other: the AP has just let go of the old association, and a new
 * attempt is accepted at once. esp_wifi_set_config() empties the blacklist,
 * so the first retry after an ASSOC_FAIL does that, once until the next
 * address: an AP that keeps refusing gets the driver's own pace. Ready on
 * such a boot: 8.8 s -> 4.3 s. (Leaving cleanly avoids the refusal; the PWR
 * key's power-off does, net_wifi_leave().) Written by the event task, read
 * by the sm task. */
static volatile uint16_t s_last_reason;
static volatile bool s_quick_spent;

/* Left for a power-off (net_wifi_leave()): nothing joins until net_wifi_stay()
 * does. Then its rejoin is under way (s_rejoining) until an address or a
 * disconnect: it is the state machine's retry, and the state machine's own
 * retries leave it alone (net_wifi_sta_connect()). The button task leaves and
 * stays, the sm task connects, the event task sees how it ends: s_mux keeps
 * each one's look at these flags, and at s_want_connect, together with its
 * change of them. */
static bool s_leaving;
static volatile bool s_rejoining;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

uint32_t net_wifi_retries(void) { return s_retries; }

bool net_wifi_refused(void) { return s_last_reason == WIFI_REASON_ASSOC_FAIL && !s_quick_spent; }

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WIFI_EVENT_STA_START) {
        if (s_want_connect) {
            esp_wifi_connect();
        }
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        if (!s_want_connect) {
            return; /* a scan ended, not a lost connection */
        }
        const wifi_event_sta_disconnected_t *d = data;
        ESP_LOGW(TAG, "disconnected, reason %d", d->reason);
        s_rejoining   = false;
        s_last_reason = d->reason;
        s_retries++;
        ui_set_wifi(false);
        app_sm_post(EV_WIFI_DOWN);
    }
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    const ip_event_got_ip_t *e = data;
    char ip[20];
    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
    ESP_LOGI(TAG, "got ip %s", ip);
    s_rejoining   = false;
    s_retries     = 0;
    s_last_reason = 0;
    s_quick_spent = false;
    ui_set_wifi(true);
    app_sm_post(EV_WIFI_UP);
}

esp_err_t net_init_common(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");

    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init");

    ESP_RETURN_ON_ERROR(
        esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL),
        TAG, "wifi handler");
    ESP_RETURN_ON_ERROR(
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_got_ip, NULL, NULL),
        TAG, "ip handler");
    return ESP_OK;
}

void net_wifi_ensure_sta_netif(void)
{
    if (!s_sta_netif) {
        esp_netif_create_default_wifi_sta();
        s_sta_netif = true;
    }
}

/* Forget that the STA was ever brought up, so the next net_wifi_sta_connect()
 * does a full esp_wifi_start() -- which fires STA_START and associates -- rather
 * than a bare re-associate. Provisioning calls this when it stops the radio to
 * raise its AP; without it, a save-and-reconnect after an earlier successful
 * connect would call esp_wifi_connect() on a stopped driver and never join. The
 * STA netif itself is kept (s_sta_netif), so only the run-state flags reset. */
void net_wifi_sta_forget(void)
{
    portENTER_CRITICAL(&s_mux);
    s_sta_started  = false;
    s_want_connect = false;
    s_rejoining    = false; /* the radio is stopped: no attempt is under way */
    portEXIT_CRITICAL(&s_mux);
    s_retries      = 0; /* what comes next is a new network's first try */
    s_last_reason  = 0;
    s_quick_spent  = false;
}

void net_wifi_sta_stop(void)
{
    portENTER_CRITICAL(&s_mux);
    s_want_connect = false; /* the disconnect below is ours, not a dropped link */
    s_rejoining    = false;
    portEXIT_CRITICAL(&s_mux);
    esp_wifi_stop();
    s_sta_started = false;
    /* Stopped to join another network, whose retry ladder starts from the
     * beginning: attempts to rejoin the old one while it was gone must not
     * count against it. */
    s_retries     = 0;
    s_last_reason = 0;
    s_quick_spent = false;
    ui_set_wifi(false);
}

/* The board is about to be switched off: a deauthentication tells the AP the
 * association is over, so that it does not hold it for the next power-on to
 * be refused (the comment at s_last_reason). The state machine is told the
 * network is gone, as for any drop, but nothing rejoins (s_leaving): the
 * disconnect is ours (s_want_connect), so the driver's own event posts
 * nothing. */
void net_wifi_leave(void)
{
    portENTER_CRITICAL(&s_mux);
    const bool leave = !s_leaving && s_want_connect; /* none on setup's hotspot, or before the first connect */
    if (leave) {
        s_leaving      = true;
        s_want_connect = false;
        s_rejoining    = false;
    }
    portEXIT_CRITICAL(&s_mux);
    if (!leave) {
        return;
    }
    const esp_err_t err = esp_wifi_disconnect();
    ui_set_wifi(false);
    app_sm_post(EV_WIFI_DOWN);
    ESP_LOGI(TAG, "left the network for the power-off (%s)", esp_err_to_name(err));
}

/* The power-off did not come: back to the network that was left. This is the
 * state machine's retry (s_rejoining), and what follows is the usual: an
 * address (EV_WIFI_UP), or a disconnect that the state machine retries. */
void net_wifi_stay(void)
{
    portENTER_CRITICAL(&s_mux);
    const bool join = s_leaving && s_sta_started; /* not if setup has stopped the station since */
    s_leaving = false;
    if (join) {
        s_want_connect = true;
        s_rejoining    = true;
    }
    portEXIT_CRITICAL(&s_mux);
    if (!join) {
        return;
    }
    ESP_LOGI(TAG, "still on after all: rejoining");
    const esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        /* As a failed attempt's disconnect would: the state machine's retries
         * take it from here. */
        ESP_LOGW(TAG, "rejoining failed: %s", esp_err_to_name(err));
        s_rejoining = false;
        s_retries++;
        app_sm_post(EV_WIFI_DOWN);
    }
}

bool net_wifi_sta_info(char *ssid, size_t ssid_cap, char *ip, size_t ip_cap)
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (netif == NULL || esp_netif_get_ip_info(netif, &info) != ESP_OK || info.ip.addr == 0) {
        return false;
    }
    snprintf(ip, ip_cap, IPSTR, IP2STR(&info.ip));
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        snprintf(ssid, ssid_cap, "%s", (const char *)ap.ssid);
    } else {
        ssid[0] = '\0';
    }
    return true;
}

void net_device_name(char *out, size_t cap)
{
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP) != ESP_OK) {
        ESP_LOGE(TAG, "no access point MAC address: the device's name ends in 0000");
    }
    devname_format(mac, out, cap);
}

/* esp_wifi_set_max_tx_power requires the driver to be started, so every caller
 * invokes this right after its esp_wifi_start(). Never fatal: a board that
 * refuses the cap still runs, just closer to the brownout. */
void net_wifi_limit_tx_power(void)
{
    const esp_err_t err = esp_wifi_set_max_tx_power(WIFI_MAX_TX_QDBM);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "TX power capped at %d.%d dBm (brownout guard)", WIFI_MAX_TX_QDBM / 4,
                 (WIFI_MAX_TX_QDBM % 4) * 25);
    } else {
        ESP_LOGW(TAG, "could not cap TX power: %s", esp_err_to_name(err));
    }
}

esp_err_t net_wifi_sta_connect(const app_config_t *cfg)
{
    /* Left for a power-off, nothing joins until net_wifi_stay(); a rejoin of
     * its own under way is this retry already. A station that has to be
     * started is started all the same, without joining (STA_START joins only
     * if s_want_connect): net_wifi_stay() joins it. */
    portENTER_CRITICAL(&s_mux);
    const bool held = s_leaving || s_rejoining;
    if (!s_leaving) {
        s_want_connect = true;
    }
    portEXIT_CRITICAL(&s_mux);

    if (s_sta_started) {
        if (held) {
            return ESP_OK;
        }
        /* A retry: the driver is already up, so just re-associate -- after an
         * association the AP refused, with the driver's blacklist emptied
         * (s_last_reason), once. The same config again changes nothing else. */
        if (net_wifi_refused()) {
            s_quick_spent = true;
            wifi_config_t wc;
            if (esp_wifi_get_config(WIFI_IF_STA, &wc) == ESP_OK && esp_wifi_set_config(WIFI_IF_STA, &wc) == ESP_OK) {
                ESP_LOGI(TAG, "the access point refused the association; asking again at once");
            }
        }
        return esp_wifi_connect();
    }

    net_wifi_ensure_sta_netif();

    /* Not snprintf: wifi_config_t.sta.ssid is exactly 32 bytes with no room
     * for a terminator, so snprintf would silently drop the last character of
     * a legal 32-character SSID. The struct is zeroed, and esp_wifi treats a
     * NUL-padded field as the SSID. Same for the 64-byte passphrase. */
    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, cfg->wifi_ssid, strnlen(cfg->wifi_ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, cfg->wifi_pass, strnlen(cfg->wifi_pass, sizeof(wc.sta.password)));

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "sta mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "sta config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    net_wifi_limit_tx_power();

    s_sta_started = true;
    ESP_LOGI(TAG, "associating with \"%s\"", cfg->wifi_ssid);
    return ESP_OK; /* STA_START fires, whose handler calls esp_wifi_connect() */
}
