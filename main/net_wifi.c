#include "net_wifi.h"

#include <stdio.h>
#include <string.h>

#include "app_sm.h"
#include "core/listen.h"
#include "core/sleepgate.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "nvs_flash.h"
#include "ui.h"

static const char *TAG = "net";

/* core/listen.c names ESP-IDF's reasons by number (it has no ESP-IDF headers). */
_Static_assert(WIFI_REASON_NO_AP_FOUND == 201 && WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY == 210 &&
                   WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD == 211 &&
                   WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD == 212 && WIFI_REASON_MIC_FAILURE == 14 &&
                   WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT == 15 && WIFI_REASON_IE_IN_4WAY_DIFFERS == 17 &&
                   WIFI_REASON_802_1X_AUTH_FAILED == 23 && WIFI_REASON_AUTH_FAIL == 202 &&
                   WIFI_REASON_HANDSHAKE_TIMEOUT == 204,
               "listen_why()'s numbers are not ESP-IDF's");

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
/* Beacons from one the quiet listens to to the next; under 2, the quiet
 * changes nothing. Only a bring-up build ever writes it (`radio listen`). */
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

/* The listen interval the access point is told when the station joins
 * (core/listen.h has the rule, with its tests): the quiet's (s_ps_listen)
 * while Battery saver is on, until this network shows it cannot take a number
 * that long, and ESP-IDF's own 3 otherwise. The record is about one set of
 * credentials (listen_credentials(), at every connect): setup opened and left
 * keeps it.
 *
 * The driver has one number for both: the association request carries
 * wifi_sta_config_t.listen_interval, and WIFI_PS_MAX_MODEM sleeps by the
 * same field, whenever it is read. So the number is only ever set just
 * before an association (listen_config()), and what the station sleeps by
 * is what it last said: s_listen_said. (The driver rounds what it sleeps by
 * to a multiple of the access point's DTIM period, which can be more than
 * was said: docs/hardware.md.) WIFI_PS_MIN_MODEM does not look at the field
 * (it sleeps by the DTIM period), so nothing changes outside the quiet.
 *
 * s_linked: the station has an address, so what ends next is a link, not an
 * attempt. s_leave: the next disconnection is the station's own doing, and
 * says nothing of the network (LEAVE_OWN), or a bring-up build's `radio
 * drop`, which is counted as a link lost (LEAVE_AS_LOST). s_rejoined_for:
 * the number the station last left the network to say, so that it leaves
 * once for it and not again if the config would not take it. All under
 * s_mux. */
static listen_t s_listen;
static bool s_linked;
static volatile bool s_listen_saver;
static uint8_t s_listen_said = LISTEN_SAFE, s_rejoined_for;
static enum { LEAVE_NONE, LEAVE_OWN, LEAVE_AS_LOST } s_leave;
#if !CONFIG_VOCAKEY_ENABLE_HID
static volatile bool s_ps_every;    /* `radio ps 0`: the quiet at every beacon */
static volatile bool s_ps_as_quiet; /* `radio quiet 1`: as in the quiet, whatever the gate says */
#endif

static bool ps_quiet(void)
{
#if !CONFIG_VOCAKEY_ENABLE_HID
    if (s_ps_as_quiet) {
        return true;
    }
#endif
    return s_ps_quiet;
}

static unsigned ps_listen(void)
{
#if !CONFIG_VOCAKEY_ENABLE_HID
    if (s_ps_every) {
        return 0;
    }
#endif
    return s_ps_listen;
}

/* What an association now would say. Takes s_mux. */
static unsigned listen_now(void)
{
    portENTER_CRITICAL(&s_mux);
    const unsigned beacons = listen_announce(&s_listen, s_ps_listen, s_listen_saver);
    portEXIT_CRITICAL(&s_mux);
    return beacons;
}

void net_wifi_listen_saver(bool on) { s_listen_saver = on; }

/* Before an association, from a task whose stack is internal (the config is
 * kept in NVS): the driver's config says the number this one is to say.
 * `again`: set it even if it is the one it has, which empties the driver's
 * blacklist (s_last_reason). */
static void listen_config(bool again)
{
    const unsigned listen = listen_now();
    wifi_config_t wc;
    if (esp_wifi_get_config(WIFI_IF_STA, &wc) != ESP_OK || (!again && wc.sta.listen_interval == listen)) {
        return;
    }
    const unsigned said    = wc.sta.listen_interval;
    wc.sta.listen_interval = (uint16_t)listen;
    if (esp_wifi_set_config(WIFI_IF_STA, &wc) != ESP_OK) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    s_listen_said = (uint8_t)listen;
    portEXIT_CRITICAL(&s_mux);
    if (said != listen) {
        ESP_LOGI(TAG, "the access point is told a listen interval of %u beacons, not %u", listen, said);
    }
}

/* Leaves the network, for the state machine to join it again (EV_WIFI_DOWN).
 * `as`: what the disconnection is to count as. */
static esp_err_t listen_leave(int as)
{
    portENTER_CRITICAL(&s_mux);
    s_leave = as;
    portEXIT_CRITICAL(&s_mux);
    const esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_mux);
        s_leave = LEAVE_NONE; /* no disconnection will come of it */
        portEXIT_CRITICAL(&s_mux);
    }
    return err;
}

static void listen_log(listen_act_t act)
{
    static const char *const what[] = {
        [LISTEN_TRY_SAFE] = "does not get in: the next attempt says",
        [LISTEN_TRY_LONG] = "is not what keeps it out: no better with",
        [LISTEN_GIVEN_UP] = "is given up on this network: from here on",
    };
    if (act != LISTEN_AS_BEFORE) {
        ESP_LOGW(TAG, "a listen interval of %u beacons %s %d", (unsigned)s_ps_listen, what[act], LISTEN_SAFE);
    }
}

/* The event task. An attempt to join ended without an address, or a link
 * ended (`linked`), or went without a beacon for the driver's timeout
 * (`timeout`): core/listen.h is told, with what it needs to judge it. A lost
 * link counts only if the driver listened that far apart at the time (the
 * quiet); `as_lost` says it did. */
static void listen_event(bool linked, bool timeout, unsigned reason, bool as_lost)
{
    const uint32_t now_s = (uint32_t)(esp_timer_get_time() / 1000000);
    listen_act_t act     = LISTEN_AS_BEFORE;
    portENTER_CRITICAL(&s_mux);
    const unsigned said = s_listen_said;
    if (!linked) {
        act = listen_failed(&s_listen, said, reason);
    } else if (listen_lost(&s_listen, said, as_lost || s_ps_rec.told == SLEEPGATE_WIFI_LISTEN, timeout, now_s)) {
        act = LISTEN_GIVEN_UP;
    }
    portEXIT_CRITICAL(&s_mux);
    listen_log(act);
}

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

/* The tcpip task: a gratuitous ARP, "this address is at this station". */
static esp_err_t announce_address_cb(void *ctx)
{
    struct netif *netif = esp_netif_get_netif_impl(ctx);
    if (netif != NULL && netif_is_link_up(netif) && !ip4_addr_isany_val(*netif_ip4_addr(netif))) {
        etharp_gratuitous(netif);
    }
    return ESP_OK;
}

/* The station has stopped listening to one beacon in several. Whoever on the
 * network asked for its address meanwhile may have been heard by none of the
 * beacons it listened to, and a computer gives up asking for a while after a
 * few tries (macOS: five, then 20 s in which it does not ask at all). The
 * station's own announcement ends that: a computer takes the address from
 * any ARP packet that comes from it. */
static void announce_address(void)
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif != NULL) {
        (void)esp_netif_tcpip_exec(announce_address_cb, netif);
    }
}

/* What is wanted now, and what the record says to do about it. `patient`:
 * not before the wait that a failure left (the worker's passes; an upload
 * and the settings page do not wait). Takes s_mux. */
static sleepgate_wifi_act_t ps_look(bool again, bool patient, sleepgate_wifi_t *want)
{
    portENTER_CRITICAL(&s_mux);
    const int64_t now = esp_timer_get_time();
    *want = sleepgate_wifi(s_ps_upload, ps_quiet(), now < s_ps_page_until_us, ps_listen());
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
    bool woke = false;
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
        woke          = ok && s_ps_rec.told == SLEEPGATE_WIFI_LISTEN && want != SLEEPGATE_WIFI_LISTEN;
        s_ps_retry_us = esp_timer_get_time() + (int64_t)sleepgate_wifi_told(&s_ps_rec, want, ok) * 1000;
        portEXIT_CRITICAL(&s_mux);
    }
    xSemaphoreGive(s_ps_lock);
    if (woke) {
        announce_address();
    }
}

void net_wifi_ps_sync(void)
{
    ps_apply(false, true);
    if (!ps_quiet()) {
        return; /* nearly every pass */
    }
    /* Quiet, and the driver listens by the number the link said. If an
     * association now would say another (Battery saver was switched on
     * after it; the long number was given up on a link that holds), this is
     * the moment to leave for it: core/listen.h says why. Once for a
     * number, in case the config would not take it. */
    portENTER_CRITICAL(&s_mux);
    const unsigned to_say = listen_announce(&s_listen, s_ps_listen, s_listen_saver);
    const bool leave      = s_rejoined_for != to_say && s_leave == LEAVE_NONE &&
                            listen_rejoin(s_listen_said, to_say, s_linked,
                                          s_ps_rec.told == SLEEPGATE_WIFI_LISTEN && !s_ps_rec.pending);
    if (leave) {
        s_rejoined_for = (uint8_t)to_say;
    }
    portEXIT_CRITICAL(&s_mux);
    if (leave) {
        ESP_LOGI(TAG, "leaving the network to join it again with a listen interval of %u beacons", to_say);
        (void)listen_leave(LEAVE_OWN);
    }
}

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
    portENTER_CRITICAL(&s_mux);
    const listen_t l = s_listen;
    portEXIT_CRITICAL(&s_mux);
    *out = (net_wifi_probe_t){
        .ps           = esp_wifi_get_ps(&ps) == ESP_OK ? (int)ps : -1,
        .upload       = s_ps_upload,
        .quiet        = ps_quiet(),
        .page         = esp_timer_get_time() < s_ps_page_until_us,
        .coex         = s_ps_coex,
        .every        = s_ps_every,
        .gave_up      = l.safe,
        .trying       = l.trying,
        .saver        = s_listen_saver,
        .listen_assoc = esp_wifi_get_config(WIFI_IF_STA, &wc) == ESP_OK ? wc.sta.listen_interval : 0,
        .listen_want  = s_ps_listen,
        .fails        = l.fails,
        .drops        = l.drops,
    };
}

void net_wifi_ps_listen(bool on)
{
    s_ps_every = !on;
    ps_apply(false, false);
}

void net_wifi_ps_as_quiet(bool on)
{
    s_ps_as_quiet = on;
    ps_apply(false, false);
}

esp_err_t net_wifi_listen_set(unsigned beacons)
{
    portENTER_CRITICAL(&s_mux);
    s_ps_listen    = (uint8_t)beacons;
    s_listen       = (listen_t){.key = s_listen.key}; /* another number: nothing is held against it yet */
    s_rejoined_for = 0;
    portEXIT_CRITICAL(&s_mux);
    ps_apply(false, false); /* under 2 the quiet goes to every beacon now */
    /* The number is told at an association: leave, and the state machine
     * rejoins (EV_WIFI_DOWN), which sets it (net_wifi_sta_connect()). An
     * attempt that is under way is given up for the same. */
    return listen_leave(LEAVE_OWN);
}

esp_err_t net_wifi_listen_drop(void)
{
    portENTER_CRITICAL(&s_mux);
    const bool linked = s_linked;
    portEXIT_CRITICAL(&s_mux);
    return linked ? listen_leave(LEAVE_AS_LOST) : ESP_ERR_INVALID_STATE;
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
    } else if (id == WIFI_EVENT_STA_BEACON_TIMEOUT) {
        /* No beacon for the driver's 6 s. It asks the access point whether
         * it is still there, and the link holds if that is answered: nothing
         * else tells of it. If this one gives the long listen interval up
         * and the link holds, the UI worker's next pass leaves the network
         * for the short one (net_wifi_ps_sync()). */
        portENTER_CRITICAL(&s_mux);
        const bool linked = s_linked && s_want_connect;
        portEXIT_CRITICAL(&s_mux);
        if (linked) {
            listen_event(true, true, WIFI_REASON_BEACON_TIMEOUT, false);
        }
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        portENTER_CRITICAL(&s_mux);
        const bool linked = s_linked;
        const bool wanted = s_want_connect;
        const int leave   = s_leave;
        s_linked          = false;
        s_leave           = LEAVE_NONE;
        portEXIT_CRITICAL(&s_mux);
        if (!wanted) {
            return; /* a scan ended, not a lost connection */
        }
        ESP_LOGW(TAG, "disconnected, reason %d", d->reason);
        if (leave != LEAVE_OWN) {
            listen_event(linked, false, d->reason, leave == LEAVE_AS_LOST);
        }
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
    portENTER_CRITICAL(&s_mux);
    s_linked               = true;
    s_leave                = LEAVE_NONE; /* a new link: no leaving of the last one is still to come */
    const listen_act_t act = listen_joined(&s_listen);
    if (s_listen_said == listen_announce(&s_listen, s_ps_listen, s_listen_saver)) {
        s_rejoined_for = 0; /* it said what it was to say: the next change of the number may leave for it again */
    }
    portEXIT_CRITICAL(&s_mux);
    listen_log(act);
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
    s_linked       = false;
    s_leave        = LEAVE_NONE;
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
    s_linked       = false;
    s_leave        = LEAVE_NONE;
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
    /* Unless an association now would say another listen interval than the
     * config has (Battery saver switched, or the long one given up, since
     * the last one): the config is not set from this task, whose stack is
     * in PSRAM (the driver keeps it in NVS). The state machine's retry sets
     * it and joins (listen_config()). */
    portENTER_CRITICAL(&s_mux);
    const bool stale = s_listen_said != listen_announce(&s_listen, s_ps_listen, s_listen_saver);
    portEXIT_CRITICAL(&s_mux);
    const esp_err_t err = stale ? ESP_ERR_INVALID_STATE : esp_wifi_connect();
    if (err != ESP_OK) {
        /* As a failed attempt's disconnect would: the state machine's retries
         * take it from here. */
        ESP_LOGW(TAG, "rejoining left to the state machine: %s", stale ? "another listen interval" : esp_err_to_name(err));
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
    /* What is known of the listen interval is known of these credentials. */
    if (listen_credentials(&s_listen, cfg->wifi_ssid, cfg->wifi_pass)) {
        s_rejoined_for = 0;
    }
    portEXIT_CRITICAL(&s_mux);

    if (s_sta_started) {
        if (held) {
            return ESP_OK;
        }
        /* A retry: the driver is already up, so just re-associate -- after an
         * association the AP refused, with the driver's blacklist emptied
         * (s_last_reason), once. The same config again changes nothing else.
         * And with the listen interval this association is to say, if it is
         * not the one the last said (s_listen). */
        const bool refused = net_wifi_refused();
        if (refused) {
            s_quick_spent = true;
            ESP_LOGI(TAG, "the access point refused the association; asking again at once");
        }
        listen_config(refused);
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
     * hold it. The quiet sleeps by the same field (s_listen says which
     * number, and that the driver's rounding to the DTIM period can make it
     * sleep longer than was said here). 3 is also what ESP-IDF says when the
     * field is left at 0. */
    const unsigned listen  = listen_now();
    wc.sta.listen_interval = (uint16_t)listen;

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "sta mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "sta config");
    portENTER_CRITICAL(&s_mux);
    s_listen_said = (uint8_t)listen;
    portEXIT_CRITICAL(&s_mux);
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    net_wifi_limit_tx_power();

    s_sta_started = true;
    ESP_LOGI(TAG, "associating with \"%s\"", cfg->wifi_ssid);
    return ESP_OK; /* STA_START fires, whose handler calls esp_wifi_connect() */
}
