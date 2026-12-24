#include "ble_kbd.h"

#include "sdkconfig.h"

#if CONFIG_VOCAKEY_ENABLE_BLE

#include <string.h>

#include "core/hid_codes.h"
#include "esp_bt.h"
#include "esp_check.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "nvs.h"
#include "esp_timer.h"
#include "net_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble";

/* The keyboard's name in the computer's Bluetooth list: the device's name,
 * "VocaKey-A1B2", the same as its setup hotspot's (net_device_name()). Set in
 * ble_kbd_start(), before anything reads it. advertise_locked() sends it whole
 * in the 31-byte advertisement, beside the flags, the appearance and the HID
 * UUID: that leaves room for 18 bytes. A computer that paired while the name
 * was another keeps the name it learned then until it pairs again; the bond
 * itself is unaffected, since the address did not change. */
#define ADV_NAME_MAX 18
_Static_assert(DEVNAME_LEN <= ADV_NAME_MAX, "the device's name does not fit the advertisement");
static char s_name[DEVNAME_CAP];
#define APPEARANCE_KEYBOARD 0x03C1
#define UUID16_HID 0x1812
#define REPORT_ID_KBD 1

/* A host that connects but never encrypts is either not paired with us or not
 * allowed to pair now. With one connection slot, it must not squat on it. */
#define ENCRYPT_DEADLINE_US (30 * 1000 * 1000)

/* The back-pressure for a link that carries fewer reports than typing hands
 * it. The controller holds 12 reports; one it has no room for waits in the
 * host stack, in an mbuf of the smallest msys pool (12 blocks), where every
 * small packet comes from: os_msys_get_pkthdr() takes the first pool big
 * enough and never falls back to the next. Were that pool to run dry,
 * nimble_hidd could not read the protocol mode for the next report (the
 * report fails, typing aborts) or get the report's own mbuf (it asserts). So
 * a report waits while fewer than MIN_FREE_MBUFS of that pool's blocks are
 * free, and is given up on ("link congested") when the link has not drained
 * for DRAIN_WAIT_MS. (Counted over every msys pool, as it once was, the gate
 * never closed: the larger pool's 24 untouched blocks kept the count above 6
 * while the small one ran out.) A report waiting there holds two blocks (its
 * ATT header and its data; the protocol mode's read borrows one and gives it
 * back first).
 *
 * A release (no key, no modifier) may use that headroom: it waits only while
 * fewer than RELEASE_MIN_FREE blocks are free, its own two and one to spare.
 * Held back as long as a press, it could be given up on while its press still
 * waits in the stack; that press would go out once the link recovers, with
 * nothing behind it to let go, and the host would repeat the key. The press
 * after it waits for MIN_FREE_MBUFS again. */
#define MIN_FREE_MBUFS   6
#define RELEASE_MIN_FREE 3
#define DRAIN_WAIT_MS    500

/* Advertising runs at two rates, the way Apple's Accessory Design Guidelines
 * (R32, section 57.5) ask: fast at first, then one of their longer intervals.
 * Fast while a host is probably looking for the board: for ADV_FAST_US after
 * power-on, a disconnect, switching Bluetooth on or erasing the pairings, and
 * throughout a pairing window. Slow otherwise -- a USB-only user who never
 * paired, a paired laptop that is asleep or away -- at 211.25 ms, 4 to 6 times
 * fewer advertising events. What a slower rate costs is reconnection time: a
 * Mac looks for its paired keyboard with a 30 ms scan window every 300 ms (its
 * own log), and found the board a median 1.3 s (0.1 to 3.5 s) after slow
 * advertising began, 0.5 s at the fast rate; at Apple's 1022.5 ms it would
 * take about five times as long. */
#define ADV_FAST_MIN_MS 30
#define ADV_FAST_MAX_MS 50
#define ADV_SLOW_ITVL   338 /* 211.25 ms, in 0.625 ms units */
#define ADV_FAST_US     (30 * 1000 * 1000)

/* Changing advertising means stopping it and starting it again, and the
 * controller may already have taken a connection from the old advertising
 * when the stop arrives; its Connection Complete event can then come after
 * the stop's Command Complete. Started again before that event is handled,
 * NimBLE would credit the connection to the new advertising and forget that
 * advertising, which the controller keeps running: the host would then drop
 * the next connection as unclaimed and never advertise again. So a start
 * after a stop waits this long; a late event is then handled first: with
 * nothing advertising, NimBLE drops that connection, the host tries again
 * and finds the new advertising. */
#define ADV_RESTART_GAP_US (100 * 1000)

/* Peripheral latency lets the board sleep through up to that many connection
 * events in a row when it has nothing to send. Whatever it has to send goes
 * out at the next event (measured: a report after idle is acknowledged a
 * median 12-13 ms later at 15 ms / latency 22, as at latency 0), so keystrokes
 * are not delayed; only what the host sends (the Caps Lock LED) can wait up to
 * latency + 1 intervals.
 *
 * macOS sets it itself: about a second after a keyboard connects it moves the
 * link to 15 ms, latency 22, timeout 2 s (its log: "LEHID-15ms"). A host that
 * leaves the latency at 0 is asked, CONN_PARAMS_DELAY_US after the link is
 * encrypted (when it has finished setting the link up; asked during that, the
 * request can collide with its own procedures), for the same interval and
 * latency, within Apple's rules for a connection parameter request (Accessory
 * Design Guidelines R32, section 57.6): interval min >= 15 ms and a multiple
 * of 15, max >= min + 15 ms or both 15 ms, latency <= 30, interval max x
 * (latency + 1) <= 6 s, supervision timeout 6 to 18 s and > interval max x
 * (latency + 1) x 3. A host that chose a latency of its own is left alone. */
#define CONN_ITVL_MIN        12   /* 15 ms, in 1.25 ms units */
#define CONN_ITVL_MAX        12
#define CONN_LATENCY         22
#define CONN_TIMEOUT         600  /* 6 s, in 10 ms units */
#define CONN_PARAMS_DELAY_US (5 * 1000 * 1000)
_Static_assert(CONN_ITVL_MIN * 125 % 1500 == 0 &&
                   (CONN_ITVL_MAX >= CONN_ITVL_MIN + 12 || (CONN_ITVL_MIN == 12 && CONN_ITVL_MAX == 12)),
               "Apple: interval rules");
_Static_assert(CONN_LATENCY <= 30, "Apple: peripheral latency <= 30");
_Static_assert(CONN_ITVL_MAX * 125 / 100 * (CONN_LATENCY + 1) <= 6000, "Apple: interval max x (latency + 1) <= 6 s");
_Static_assert(CONN_TIMEOUT >= 600 && CONN_TIMEOUT <= 1800, "Apple: supervision timeout 6 to 18 s");
_Static_assert(CONN_TIMEOUT * 10 > CONN_ITVL_MAX * 125 / 100 * (CONN_LATENCY + 1) * 3,
               "Apple: supervision timeout > interval max x (latency + 1) x 3");

/* The same keyboard as the USB descriptor: modifiers, reserved, six keys, and
 * the LED output report the host writes Caps Lock into. Report ID 1.
 *
 * The six keys' range runs to HID_KEYCODE_MAX, in the items' two-byte forms
 * (0x26 LOGICAL_MAXIMUM, 0x2A USAGE_MAXIMUM): the one-byte form is signed, and
 * 0xFF in it would read as -1. It once stopped at 0x65, and hosts dropped
 * ABNT2's / and ? (HID_KEY_INTL1, 0x87) as no key.
 *
 * A paired host keeps the map it read when it paired. A change reaches it when
 * it pairs again, or after a Service Changed indication (macOS then reads the
 * map again; seen on the board). */
_Static_assert(HID_KEYCODE_MAX <= 0xFF, "a key is one byte of the report; the map below writes the low byte only");
static const uint8_t s_report_map[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, REPORT_ID_KBD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x03,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x03,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x26, HID_KEYCODE_MAX, 0x00,
    0x05, 0x07, 0x19, 0x00, 0x2A, HID_KEYCODE_MAX, 0x00, 0x81, 0x00,
    0xC0,
};

static esp_hid_raw_report_map_t s_maps[] = {{.data = s_report_map, .len = sizeof(s_report_map)}};

static esp_hid_device_config_t s_hid_cfg = {
    .vendor_id         = 0x303A, /* Espressif, as on USB */
    .product_id        = 0x4004,
    .version           = 0x0100,
    .device_name       = s_name, /* esp_hidd keeps a copy (strdup) and does nothing else with it */
    .manufacturer_name = "VocaKey",
    .serial_number     = "000001",
    .report_maps       = s_maps,
    .report_maps_len   = 1,
};

static esp_hidd_dev_t *s_hid;
static struct os_mempool *s_report_pool; /* where a report's mbufs come from (MIN_FREE_MBUFS) */
static uint8_t s_own_addr_type;
static volatile uint8_t s_battery = 100; /* full until read: a 0 makes the computer warn of a low battery */
static volatile bool s_started;
static volatile bool s_enabled = true; /* switched on: advertises and takes connections */
static bool s_synced; /* the host has synced: advertising can start (under s_adv_lock) */

/* Connection state. Written from the NimBLE host task; read from others as
 * plain flags, which is all they need. */
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_encrypted;
static volatile uint32_t s_connections; /* ble_kbd_connections() */
static volatile uint16_t s_conn_itvl;   /* ble_kbd_conn_interval() */

/* Until when a new host may pair even though one is already paired. 64 bits,
 * so it is read and written under a spinlock: the window can be reopened from
 * any task, and is read on the host task and the state machine's. */
static int64_t s_pair_until_us;
static portMUX_TYPE s_window_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_timer_handle_t s_encrypt_timer, s_window_timer, s_params_timer;

/* The advertising's rate (advertise_locked()), all under s_adv_lock. */
static int64_t s_fast_until_us;  /* advertise fast until then, or through a pairing window */
static int64_t s_adv_stopped_us; /* advertising was last stopped then (ADV_RESTART_GAP_US) */
static bool s_adv_fast, s_adv_open; /* what the advertising that runs was started as */
static esp_timer_handle_t s_adv_timer; /* calls advertise() when the fast spell ends, or the gap */

/* Advertising is a sequence of calls (stop, choose, set fields, start) and it
 * is begun from four contexts: the host task (disconnects), the esp_timer task
 * (the window closing, the fast spell ending), the HID event task (sync), and
 * whichever task calls ble_kbd_open_pairing() or ble_kbd_forget_all(). Each
 * NimBLE call is thread-safe on its own; this keeps the sequences from
 * interleaving, and keeps a bond count read mid-erase from choosing the wrong
 * mode.
 *
 * NimBLE invokes gap_event() without its own host lock held, and nothing here
 * waits for the host task while holding this one, so the two cannot deadlock.
 * Recursive as a precaution: were a NimBLE call made under it ever to deliver
 * a GAP event on the calling task, that task takes it again instead of hanging. */
static SemaphoreHandle_t s_adv_lock;

static void adv_lock(void) { xSemaphoreTakeRecursive(s_adv_lock, portMAX_DELAY); }
static void adv_unlock(void) { xSemaphoreGiveRecursive(s_adv_lock); }

static int64_t pair_until(void)
{
    taskENTER_CRITICAL(&s_window_mux);
    const int64_t t = s_pair_until_us;
    taskEXIT_CRITICAL(&s_window_mux);
    return t;
}

static void set_pair_until(int64_t t)
{
    taskENTER_CRITICAL(&s_window_mux);
    s_pair_until_us = t;
    taskEXIT_CRITICAL(&s_window_mux);
}

void ble_store_config_init(void); /* NimBLE's NVS store; no public header */

static int gap_event(struct ble_gap_event *event, void *arg);

/* Encrypted with a bonded key: the only link we type into. Asked of the stack
 * rather than tracked from events, because event order is not guaranteed: a
 * paired Mac reconnects with its stored key so fast that ENC_CHANGE can be
 * handled before CONNECT. Resetting the flag in CONNECT then made a secure
 * link look unencrypted, and the deadline dropped it every 30 seconds. */
static bool link_secure(uint16_t conn)
{
    struct ble_gap_conn_desc desc;
    return conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(conn, &desc) == 0 &&
           desc.sec_state.encrypted && desc.sec_state.bonded;
}

static int bond_count(void)
{
    int n = 0;
    if (ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &n) != 0) {
        return 0;
    }
    return n;
}

static bool pairable(void)
{
    return bond_count() == 0 || esp_timer_get_time() < pair_until();
}

static void adv_timer_in(int64_t us)
{
    (void)esp_timer_stop(s_adv_timer); /* ESP_ERR_INVALID_STATE if it is not running */
    esp_timer_start_once(s_adv_timer, (uint64_t)us);
}

/* Discoverable (shows up in the host's Bluetooth list) only while a new host
 * may pair. Otherwise still connectable, so a paired host can reconnect. Fast
 * or slow as ADV_FAST_US says. Leaves advertising that is already as it should
 * be alone. Under s_adv_lock. */
static void advertise_locked(void)
{
    if (!s_synced || !s_enabled || s_conn != BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    const bool open = pairable();
    /* Read by the security manager when a pairing request arrives: outside the
     * window a new host can only pair without bonding, and gap_event drops it. */
    ble_hs_cfg.sm_bonding = open ? 1 : 0;

    /* The window timer re-advertises when a pairing window shuts; this timer,
     * when a fast spell outlasts the window. */
    const int64_t window_until = pair_until();
    const bool fast = now < s_fast_until_us || now < window_until;
    if (now < s_fast_until_us && s_fast_until_us > window_until) {
        adv_timer_in(s_fast_until_us - now);
    } else {
        (void)esp_timer_stop(s_adv_timer);
    }

    if (ble_gap_adv_active()) {
        if (fast == s_adv_fast && open == s_adv_open) {
            return;
        }
        ble_gap_adv_stop();
        s_adv_stopped_us = now;
    }
    const int64_t gap = s_adv_stopped_us + ADV_RESTART_GAP_US - now;
    if (gap > 0) {
        adv_timer_in(gap); /* then from the top again */
        return;
    }

    struct ble_hs_adv_fields f = {0};
    f.flags = (open ? BLE_HS_ADV_F_DISC_GEN : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
    f.appearance = APPEARANCE_KEYBOARD;
    f.appearance_is_present = 1;
    f.name = (uint8_t *)s_name;
    f.name_len = strlen(s_name);
    f.name_is_complete = 1;
    ble_uuid16_t hid = BLE_UUID16_INIT(UUID16_HID);
    f.uuids16 = &hid;
    f.num_uuids16 = 1;
    f.uuids16_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&f);
    if (rc != 0) {
        ESP_LOGE(TAG, "advertising data rejected: %d", rc);
        return;
    }

    struct ble_gap_adv_params p = {0};
    p.conn_mode = BLE_GAP_CONN_MODE_UND;
    p.disc_mode = open ? BLE_GAP_DISC_MODE_GEN : BLE_GAP_DISC_MODE_NON;
    p.itvl_min  = fast ? BLE_GAP_ADV_ITVL_MS(ADV_FAST_MIN_MS) : ADV_SLOW_ITVL;
    p.itvl_max  = fast ? BLE_GAP_ADV_ITVL_MS(ADV_FAST_MAX_MS) : ADV_SLOW_ITVL;
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "advertising failed to start: %d", rc);
        return;
    }
    s_adv_fast = fast;
    s_adv_open = open;
    ESP_LOGI(TAG, "advertising (%s, %s)", open ? "pairable" : "paired hosts only",
             fast ? "fast" : "every 211 ms");
}

static void advertise(void)
{
    adv_lock();
    advertise_locked();
    adv_unlock();
}

/* Advertise fast for ADV_FAST_US from now (and now, if nobody is connected). */
static void advertise_fast(void)
{
    adv_lock();
    s_fast_until_us = esp_timer_get_time() + ADV_FAST_US;
    advertise_locked();
    adv_unlock();
}

static void window_closed(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "pairing window closed");
    advertise(); /* re-advertise as not discoverable, if nobody is connected */
}

static void adv_timer_fired(void *arg)
{
    (void)arg;
    advertise(); /* slow now, or the restart gap is over */
}

/* The connection's interval, peripheral latency and supervision timeout, in one
 * line: what the host chose, or agreed to. The interval is kept for the typing
 * pace (ble_kbd_conn_interval()). */
static void log_link(const char *what, uint16_t conn)
{
    struct ble_gap_conn_desc d;
    if (ble_gap_conn_find(conn, &d) != 0) {
        return;
    }
    s_conn_itvl = d.conn_itvl;
    const unsigned itvl = d.conn_itvl * 125u; /* 1.25 ms units, in 0.01 ms */
    ESP_LOGI(TAG, "%s: interval %u.%02u ms, latency %u, timeout %u ms", what, itvl / 100, itvl % 100,
             d.conn_latency, d.supervision_timeout * 10u);
}

static void ask_for_params(void *arg)
{
    (void)arg;
    const uint16_t conn = s_conn;
    struct ble_gap_conn_desc d;
    if (!link_secure(conn) || ble_gap_conn_find(conn, &d) != 0) {
        return; /* gone; a new link asks for itself once it is encrypted */
    }
    if (d.conn_latency != 0) {
        return; /* the host chose a latency itself (macOS does) */
    }
    const struct ble_gap_upd_params p = {
        .itvl_min            = CONN_ITVL_MIN,
        .itvl_max            = CONN_ITVL_MAX,
        .latency             = CONN_LATENCY,
        .supervision_timeout = CONN_TIMEOUT,
    };
    const int rc = ble_gap_update_params(conn, &p);
    if (rc != 0) {
        ESP_LOGW(TAG, "link parameters not requested: %d", rc);
    }
}

static void encrypt_deadline(void *arg)
{
    (void)arg;
    const uint16_t conn = s_conn;
    if (conn != BLE_HS_CONN_HANDLE_NONE && !link_secure(conn)) {
        ESP_LOGW(TAG, "host never encrypted; dropping it");
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            ESP_LOGW(TAG, "connection failed: %d", event->connect.status);
            advertise();
            return 0;
        }
        s_connections++; /* first: ble_kbd_ready() must never pair the new link with the old count */
        s_conn = event->connect.conn_handle;
        if (!s_enabled) {
            /* Switched off while this connection was being made. */
            ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
            return 0;
        }
        log_link("host connected", s_conn);
        /* The flags are cleared on DISCONNECT, not here: ENC_CHANGE and
         * SUBSCRIBE for this link may already have been handled. */
        if (link_secure(s_conn)) {
            s_encrypted = true;
            return 0;
        }
        /* Ask for encryption. A paired host answers with its stored key; a new
         * one starts pairing (if the window allows bonding). Asking on a link
         * that is already encrypted would only time out. */
        ble_gap_security_initiate(s_conn);
        esp_timer_start_once(s_encrypt_timer, ENCRYPT_DEADLINE_US);
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "host disconnected (reason 0x%x)", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_encrypted = false;
        s_conn_itvl = 0;
        esp_timer_stop(s_encrypt_timer);
        esp_timer_stop(s_params_timer);
        advertise_fast(); /* the host may well be back in a moment */
        return 0;

    case BLE_GAP_EVENT_CONN_UPDATE:
        if (event->conn_update.status != 0) {
            ESP_LOGW(TAG, "link parameters not changed: %d", event->conn_update.status);
            return 0;
        }
        log_link("link parameters", event->conn_update.conn_handle);
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        if (ble_gap_conn_find(event->enc_change.conn_handle, &desc) != 0) {
            return 0;
        }
        if (event->enc_change.status != 0) {
            ESP_LOGW(TAG, "encryption failed: %d", event->enc_change.status);
            return 0;
        }
        if (!desc.sec_state.bonded) {
            /* Paired just now without bonding: the window is shut, so this is
             * a host we did not agree to. */
            ESP_LOGW(TAG, "unpaired host outside the pairing window; dropping it");
            ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            return 0;
        }
        s_encrypted = true;
        esp_timer_stop(s_encrypt_timer);
        ESP_LOGI(TAG, "link encrypted with a paired host");
        /* Peripheral latency, once the host is done setting the link up:
         * asked for in the middle of that, it can collide with the host's own
         * procedures (PHY, data length) and be refused. */
        (void)esp_timer_stop(s_params_timer);
        esp_timer_start_once(s_params_timer, CONN_PARAMS_DELAY_US);
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGD(TAG, "host %s attribute %u", event->subscribe.cur_notify ? "subscribed to" : "left",
                 event->subscribe.attr_handle);
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        /* A host we have a bond with is pairing again (it forgot us). It is
         * the same identity, so replace the old bond rather than lock it out. */
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        /* We advertise no input or output, so this is numeric comparison at
         * most (Just Works on our side). Accept only inside the window. */
        struct ble_sm_io io = {.action = event->passkey.params.action};
        if (io.action == BLE_SM_IOACT_NUMCMP) {
            io.numcmp_accept = pairable() ? 1 : 0;
            ble_sm_inject_io(event->passkey.conn_handle, &io);
        }
        return 0;
    }

    default:
        return 0;
    }
}

static void hidd_event(void *handler_args, esp_event_base_t base, int32_t id, void *event_data)
{
    (void)handler_args;
    (void)base;
    (void)event_data;
    if ((esp_hidd_event_t)id == ESP_HIDD_START_EVENT) {
        /* The host has synced: the first moment advertising can start. */
        adv_lock();
        int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
        if (rc != 0) {
            adv_unlock();
            ESP_LOGE(TAG, "no usable address: %d", rc);
            return;
        }
        s_synced = true;
        const int bonds = bond_count();
        ESP_LOGI(TAG, "%d paired host(s); pairing %s", bonds,
                 bonds == 0 ? "open until one pairs" : "open for 3 minutes");
        advertise_locked();
        adv_unlock();
    }
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run(); /* returns only on nimble_port_stop() */
    nimble_port_freertos_deinit();
}

esp_err_t ble_kbd_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    s_adv_lock = xSemaphoreCreateRecursiveMutex();
    ESP_RETURN_ON_FALSE(s_adv_lock != NULL, ESP_ERR_NO_MEM, TAG, "lock");

    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "nimble init");

    /* The pool a report's mbufs come from: the one any small packet comes
     * from, so ask for one and see. */
    struct os_mbuf *om = os_msys_get_pkthdr(0, 0);
    ESP_RETURN_ON_FALSE(om != NULL, ESP_ERR_NO_MEM, TAG, "mbuf");
    s_report_pool = om->om_omp->omp_pool;
    os_mbuf_free_chain(om);

    /* The GAP service's Device Name, which a host reads when it connects: the
     * name in the advertisement. NimBLE keeps a name set before its GAP
     * service is registered (in esp_hidd_dev_init() below); its own default,
     * CONFIG_BT_NIMBLE_SVC_GAP_DEVICE_NAME, is only for a name never set. */
    net_device_name(s_name, sizeof(s_name));
    if (ble_svc_gap_device_name_set(s_name) != 0) {
        ESP_LOGE(TAG, "device name %s not set", s_name);
    }
    ble_svc_gap_device_appearance_set(APPEARANCE_KEYBOARD);

    /* Just Works, bonded, LE Secure Connections. The board has a screen but
     * no way to enter a code, and a host shows nothing to compare against for
     * a keyboard, so the pairing window is the protection, not a passkey. */
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr; /* evict the oldest bond when full */

    /* Registers the HID, battery and device-information services, and takes
     * over ble_hs_cfg.sync_cb to post ESP_HIDD_START_EVENT. */
    ESP_RETURN_ON_ERROR(esp_hidd_dev_init(&s_hid_cfg, ESP_HID_TRANSPORT_BLE, hidd_event, &s_hid), TAG,
                        "hid service");
    ble_store_config_init();

    const esp_timer_create_args_t enc = {.callback = encrypt_deadline, .name = "ble_enc"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&enc, &s_encrypt_timer), TAG, "timer");
    const esp_timer_create_args_t win = {.callback = window_closed, .name = "ble_pair"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&win, &s_window_timer), TAG, "timer");
    const esp_timer_create_args_t adv = {.callback = adv_timer_fired, .name = "ble_adv"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&adv, &s_adv_timer), TAG, "timer");
    const esp_timer_create_args_t prm = {.callback = ask_for_params, .name = "ble_params"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&prm, &s_params_timer), TAG, "timer");

    set_pair_until(esp_timer_get_time() + (int64_t)BLE_PAIR_WINDOW_S * 1000000);
    esp_timer_start_once(s_window_timer, (uint64_t)BLE_PAIR_WINDOW_S * 1000000);

    nimble_port_freertos_init(host_task);
    s_started = true;
    /* The service starts at 0 %. After s_started, so that a level set meanwhile is not lost. */
    esp_hidd_dev_battery_set(s_hid, s_battery);
    return ESP_OK;
}

/* Not gated on the host having subscribed as well: a paired host's
 * subscriptions are restored from the bond, and whether that surfaces as an
 * event before the first dictation is not something to bet typing on. */
bool ble_kbd_ready(void)
{
    return s_enabled && s_conn != BLE_HS_CONN_HANDLE_NONE && s_encrypted;
}

uint32_t ble_kbd_connections(void) { return s_connections; }

uint16_t ble_kbd_conn_interval(void) { return s_conn_itvl; }

void ble_kbd_set_enabled(bool on)
{
    if (on) {
        s_enabled = true;
        if (!s_started && ble_kbd_start() != ESP_OK) {
            ESP_LOGE(TAG, "Bluetooth keyboard failed to start");
            return;
        }
        ESP_LOGI(TAG, "switched on");
        advertise_fast(); /* now, or as soon as the host stack has synced */
        return;
    }
    s_enabled = false;
    if (!s_started) {
        return;
    }
    ESP_LOGI(TAG, "switched off");
    adv_lock();
    if (ble_gap_adv_active()) {
        ble_gap_adv_stop();
        s_adv_stopped_us = esp_timer_get_time();
    }
    const uint16_t conn = s_conn;
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    adv_unlock();
}

bool ble_kbd_enabled(void) { return s_enabled; }

void ble_kbd_set_battery(uint8_t percent)
{
    if (percent == s_battery) {
        return;
    }
    s_battery = percent;
    if (s_started) {
        esp_hidd_dev_battery_set(s_hid, percent);
    }
}

ble_kbd_status_t ble_kbd_status(void)
{
    if (!s_started || !s_enabled) {
        return BLE_KBD_OFF;
    }
    if (ble_kbd_ready()) {
        return BLE_KBD_CONNECTED;
    }
    return pairable() ? BLE_KBD_PAIRABLE : BLE_KBD_OFF;
}

bool ble_kbd_send_report(uint8_t mod, uint8_t key)
{
    if (!s_started) {
        return false;
    }
    const int need = mod == 0 && key == 0 ? RELEASE_MIN_FREE : MIN_FREE_MBUFS;
    for (int waited = 0; s_report_pool->mp_num_free < need; waited++) {
        if (!ble_kbd_ready() || waited >= DRAIN_WAIT_MS) {
            ESP_LOGW(TAG, "report not sent: %s", ble_kbd_ready() ? "link congested" : "host gone");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (!ble_kbd_ready()) {
        return false;
    }
    uint8_t report[8] = {mod, 0, key, 0, 0, 0, 0, 0};
    return esp_hidd_dev_input_set(s_hid, 0, REPORT_ID_KBD, report, sizeof(report)) == ESP_OK;
}

#if !CONFIG_VOCAKEY_ENABLE_HID
/* For ble_kbd_probe(): the hold as it was last asked for, and how often. */
static volatile bool s_keying;
static volatile uint32_t s_keying_holds, s_keying_releases;
#endif

void ble_kbd_keying(bool on)
{
    if (!s_started) {
        return;
    }
#if !CONFIG_VOCAKEY_ENABLE_HID
    s_keying = on;
    if (on) {
        s_keying_holds = s_keying_holds + 1;
    } else {
        s_keying_releases = s_keying_releases + 1;
    }
#endif
    /* Either refuses when the controller is not up or has no modem sleep
     * (ESP_ERR_INVALID_STATE, ESP_ERR_NOT_SUPPORTED): nothing to hold then. */
    if (on) {
        (void)esp_bt_sleep_disable();
        esp_bt_controller_wakeup_request(); /* asleep now: awake for the first report */
    } else {
        (void)esp_bt_sleep_enable();
    }
}

#if !CONFIG_VOCAKEY_ENABLE_HID
void ble_kbd_probe(ble_kbd_probe_t *out)
{
    *out = (ble_kbd_probe_t){.held = s_keying, .holds = s_keying_holds, .releases = s_keying_releases};
    if (!s_started) {
        return;
    }
    out->asleep = esp_bt_controller_is_sleeping();
    struct ble_gap_conn_desc d;
    const uint16_t conn = s_conn;
    if (conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(conn, &d) == 0) {
        out->connected = true;
        out->itvl      = d.conn_itvl;
        out->latency   = d.conn_latency;
        out->timeout   = d.supervision_timeout;
        out->map_ok    = ble_hs_hci_read_chan_map(conn, out->map) == 0;
    }
}
#endif

bool ble_kbd_bonded(void)
{
    return s_started && bond_count() > 0;
}

void ble_kbd_open_pairing(void)
{
    if (!s_started) {
        return;
    }
    const int64_t window_us = (int64_t)BLE_PAIR_WINDOW_S * 1000000;
    adv_lock();
    set_pair_until(esp_timer_get_time() + window_us);
    /* Restart the timer that re-advertises as hidden when the window shuts.
     * Stopping one that already fired is a harmless ESP_ERR_INVALID_STATE. */
    (void)esp_timer_stop(s_window_timer);
    esp_timer_start_once(s_window_timer, (uint64_t)window_us);
    ESP_LOGI(TAG, "pairing window open for %d s%s", BLE_PAIR_WINDOW_S,
             s_conn != BLE_HS_CONN_HANDLE_NONE ? " (discoverable once the connected host leaves)"
                                               : "");
    advertise_locked(); /* discoverable now, if nobody is connected */
    adv_unlock();
}

/* Callable from any task. NimBLE's terminate and store calls each take the
 * host lock themselves; s_adv_lock, held throughout, keeps a disconnect or the
 * window timer from re-advertising halfway through the erase. */
void ble_kbd_forget_all(void)
{
    if (!s_started) {
        /* Bluetooth was switched off at power-on, so NimBLE never started --
         * but its pairings are still in flash, and the next start with
         * Bluetooth on would reconnect to them. With the stack down its store
         * is just an NVS namespace (ble_store_nvs.c's): wipe it there. */
        nvs_handle_t h;
        if (nvs_open("nimble_bond", NVS_READWRITE, &h) == ESP_OK) {
            const esp_err_t err = nvs_erase_all(h);
            if (err == ESP_OK) {
                (void)nvs_commit(h);
            }
            nvs_close(h);
            ESP_LOGW(TAG, "stored Bluetooth pairings erased (%s)", esp_err_to_name(err));
        }
        return;
    }
    adv_lock();
    const uint16_t conn = s_conn;
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    const int rc = ble_store_clear();
    if (rc != 0) {
        ESP_LOGE(TAG, "erasing Bluetooth pairings failed: %d", rc);
    } else {
        ESP_LOGW(TAG, "all Bluetooth pairings erased");
    }
    /* No bonds now, so pairable again -- now if nobody is connected, else on
     * the disconnect that the terminate above brings. Fast: a new host is
     * probably about to look. */
    s_fast_until_us = esp_timer_get_time() + ADV_FAST_US;
    advertise_locked();
    adv_unlock();
}

#else /* !CONFIG_VOCAKEY_ENABLE_BLE */

esp_err_t ble_kbd_start(void) { return ESP_OK; }
void ble_kbd_set_enabled(bool on) { (void)on; }
bool ble_kbd_enabled(void) { return false; }
void ble_kbd_set_battery(uint8_t percent) { (void)percent; }
bool ble_kbd_ready(void) { return false; }
uint32_t ble_kbd_connections(void) { return 0; }
uint16_t ble_kbd_conn_interval(void) { return 0; }
ble_kbd_status_t ble_kbd_status(void) { return BLE_KBD_OFF; }
bool ble_kbd_bonded(void) { return false; }
bool ble_kbd_send_report(uint8_t mod, uint8_t key) { (void)mod; (void)key; return false; }
void ble_kbd_keying(bool on) { (void)on; }
#if !CONFIG_VOCAKEY_ENABLE_HID
void ble_kbd_probe(ble_kbd_probe_t *out) { *out = (ble_kbd_probe_t){0}; }
#endif
void ble_kbd_open_pairing(void) {}
void ble_kbd_forget_all(void) {}

#endif
