#include "net_wifi.h"

#include <stdio.h>
#include <string.h>

#include "app_sm.h"
#include "core/sleepgate.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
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

/* Power saving (net_wifi.h). What was asked, by whom; what the driver has
 * of it, as far as that can be known; and s_ps_lock, which keeps two tasks'
 * calls into the driver in the order of their looks at what was asked.
 *
 * While Bluetooth is up the driver wakes the station for every beacon
 * whatever the power-save type and the listen interval say: its coexistence
 * scheme has a period of its own, one beacon, and that decides (seen on the
 * board: WIFI_PS_MAX_MODEM alone changed nothing). ESP-IDF's
 * CONFIG_ESP_COEX_POWER_MANAGEMENT with esp_wifi_coex_pwr_configure(true)
 * makes the listen interval count there too. It is switched on only together
 * with WIFI_PS_MAX_MODEM, after it, and off again before the type goes back:
 * with the default type it would change other things as well (how long the
 * station stays up after a frame), and the rest of the time is to be exactly
 * as it was. */
static SemaphoreHandle_t s_ps_lock;
static volatile bool s_ps_upload, s_ps_quiet;
static int64_t s_ps_page_until_us; /* somebody is at the settings page until then; under s_mux */
static volatile uint8_t s_ps_listen = CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS;
/* What the driver has, as far as it can be known (core/sleepgate.h has the
 * record's rule, with its tests): the type it last took, which is read back
 * after every change because the driver answers ESP_OK to a change it
 * dropped (it drops them while it is being stopped); and whether a telling
 * has failed since, after which everything is said again until one is taken
 * whole. Written under s_ps_lock and s_mux, read under either.
 *
 * The coexistence switch cannot be read back, and its call answers ESP_OK
 * whatever became of it: s_ps_coex is what was last sent, no more. So it is
 * sent again with every telling that says everything: after a type was found
 * dropped, and at every new address. (Inside the driver the switch is only a
 * flag that every change of the type looks at, so the order of the two does
 * not matter there; it is kept as described above for what the station does
 * between the two calls.) */
static sleepgate_wifi_rec_t s_ps_rec;
static bool s_ps_coex;          /* under s_ps_lock */
static volatile bool s_ps_used; /* the driver has been asked for something since the start */
/* After a failure the UI worker's passes (200 a second) do not try again
 * before this (the record says how long). Under s_mux. */
static int64_t s_ps_retry_us;

static bool ps_coex(bool on, bool again)
{
#if CONFIG_ESP_COEX_POWER_MANAGEMENT
    if (on == s_ps_coex && !again) {
        return true;
    }
    const esp_err_t err = esp_wifi_coex_pwr_configure(on);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "coexistence power management not switched %s: %s", on ? "on" : "off", esp_err_to_name(err));
        return false;
    }
    s_ps_coex = on;
#else
    (void)on; /* without Bluetooth nothing stands between the listen interval and the beacons */
    (void)again;
#endif
    return true;
}

/* What is wanted now, and what the record says to do about it. `patient`:
 * not before the wait that a failure left (the worker's passes; an upload
 * and the settings page do not wait). Takes s_mux. */
static sleepgate_wifi_act_t ps_look(bool again, bool patient, sleepgate_wifi_t *want)
{
    portENTER_CRITICAL(&s_mux);
    const int64_t now = esp_timer_get_time();
    *want = sleepgate_wifi(s_ps_upload, s_ps_quiet, now < s_ps_page_until_us, s_ps_listen);
    const sleepgate_wifi_act_t act = sleepgate_wifi_act(&s_ps_rec, *want, again, !patient || now >= s_ps_retry_us);
    portEXIT_CRITICAL(&s_mux);
    return act;
}

/* From a task that may wait: the driver is told what is wanted now, if the
 * record says so. `again`: also when it is what the record has.
 *
 * Every step is tried whatever the one before it did, except the switch on,
 * which only follows a WIFI_PS_MAX_MODEM that was taken: an upload gets its
 * awake radio even if the switch would not go off. */
static void ps_apply(bool again, bool patient)
{
    if (s_ps_lock == NULL) {
        return;
    }
    sleepgate_wifi_t want;
    /* First without the lock, 200 times a second from the UI worker: nearly
     * always there is nothing to do. */
    if (ps_look(again, patient, &want) == SLEEPGATE_WIFI_KEEP) {
        return;
    }
    xSemaphoreTake(s_ps_lock, portMAX_DELAY);
    const sleepgate_wifi_act_t act = ps_look(again, patient, &want);
    if (act != SLEEPGATE_WIFI_KEEP) {
        static const wifi_ps_type_t type[] = {
            [SLEEPGATE_WIFI_DTIM]   = WIFI_PS_MIN_MODEM,
            [SLEEPGATE_WIFI_AWAKE]  = WIFI_PS_NONE,
            [SLEEPGATE_WIFI_LISTEN] = WIFI_PS_MAX_MODEM,
        };
        const bool all = act == SLEEPGATE_WIFI_RETELL;
        s_ps_used      = true;
        bool ok        = want == SLEEPGATE_WIFI_LISTEN || ps_coex(false, all);
        wifi_ps_type_t has;
        esp_err_t err = esp_wifi_set_ps(type[want]);
        if (err == ESP_OK && (esp_wifi_get_ps(&has) != ESP_OK || has != type[want])) {
            err = ESP_ERR_INVALID_STATE; /* dropped without a word */
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi power save not set: %s", esp_err_to_name(err));
            ok = false;
        } else if (want == SLEEPGATE_WIFI_LISTEN) {
            ok = ps_coex(true, all);
        }
        portENTER_CRITICAL(&s_mux);
        s_ps_retry_us = esp_timer_get_time() + (int64_t)sleepgate_wifi_told(&s_ps_rec, want, ok) * 1000;
        portEXIT_CRITICAL(&s_mux);
    }
    xSemaphoreGive(s_ps_lock);
}

void net_wifi_ps_sync(void) { ps_apply(false, true); }

void net_wifi_ps_upload(bool on)
{
    s_ps_upload = on;
    ps_apply(false, false);
}

void net_wifi_ps_quiet(bool on) { s_ps_quiet = on; }

void net_wifi_ps_page(void)
{
    portENTER_CRITICAL(&s_mux);
    s_ps_page_until_us = esp_timer_get_time() + (int64_t)NET_WIFI_PAGE_S * 1000000;
    portEXIT_CRITICAL(&s_mux);
    ps_apply(false, false);
}

#if !CONFIG_VOCAKEY_ENABLE_HID
void net_wifi_probe(net_wifi_probe_t *out)
{
    wifi_ps_type_t ps;
    wifi_config_t wc;
    *out = (net_wifi_probe_t){
        .ps           = esp_wifi_get_ps(&ps) == ESP_OK ? (int)ps : -1,
        .upload       = s_ps_upload,
        .quiet        = s_ps_quiet,
        .page         = esp_timer_get_time() < s_ps_page_until_us,
        .coex         = s_ps_coex,
        .listen_assoc = esp_wifi_get_config(WIFI_IF_STA, &wc) == ESP_OK ? wc.sta.listen_interval : 0,
        .listen_quiet = s_ps_listen >= 2 ? s_ps_listen : 0,
    };
}

void net_wifi_ps_listen(bool on)
{
    s_ps_listen = on ? CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS : 0;
    ps_apply(false, false);
}
#endif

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
    /* The driver keeps the power saving it was told across a reconnect. But
     * it drops, without a word, a change that reaches it while it is being
     * stopped (to join another network, to raise the setup hotspot): told
     * again here, the type and the coexistence switch both, if it was ever
     * asked for anything. Until its first upload or its first quiet a device
     * has asked for nothing, and is not told here either. */
    if (s_ps_used) {
        ps_apply(true, false);
    }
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
    /* Last: until it exists nothing is asked of the driver's power saving,
     * which is then ESP-IDF's own. Without it (no memory) it stays that. */
    s_ps_lock = xSemaphoreCreateMutex();
    if (s_ps_lock == NULL) {
        ESP_LOGW(TAG, "no memory for the power saving's lock: Wi-Fi power save stays as it starts");
    }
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
    /* What the access point is told at the association: how many beacons
     * apart this station may fetch what is held for it, so for how long to
     * hold it. The quiet listens that far apart (net_wifi.h), and must not
     * listen further apart than was said here. 3 is also what ESP-IDF says
     * when the field is left at 0, as it was. */
#if CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS >= 2
    wc.sta.listen_interval = CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS;
#endif

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "sta mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "sta config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    net_wifi_limit_tx_power();

    s_sta_started = true;
    ESP_LOGI(TAG, "associating with \"%s\"", cfg->wifi_ssid);
    return ESP_OK; /* STA_START fires, whose handler calls esp_wifi_connect() */
}
