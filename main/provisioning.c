#include "provisioning.h"

#include <stdlib.h>
#include <string.h>

#include "app_sm.h"
#include "config_store.h"
#include "core/dnsreply.h"
#include "core/formdec.h"
#include "core/jsonesc.h"
#include "core/keymap.h"
#include "core/phrases.h"
#include "core/sttprof.h"
#include "ble_kbd.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include <stdbool.h>
#include "esp_wifi.h"
#include "net_wifi.h"
#include "nvs.h"
#include "ui.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "prov";

#define AP_CHANNEL 1
#define AP_MAX_CONN 2
#define AP_IP "192.168.4.1"
#define DNS_PORT 53
/* Every form value may expand to %XX. The endpoint and provider key are the
 * largest of the settings, so leave enough room to reject overlong values
 * cleanly; as much again for each transcription profile after the first (its
 * name, endpoint, model, language and key, each as %XX, and the field names);
 * then the phrases: each "&phN=", and their space as %XX, twice over
 * for what the device tidies away (doubled spaces, the ends), so that phrases
 * a little over their space are refused as that, with how far over, and not
 * as a body too large. 33 KB in all, taken from PSRAM only while a save is
 * read (post_save). */
#define MAX_BODY_SETTINGS 2400
#define MAX_BODY_PROFILE  2000
#define MAX_BODY (MAX_BODY_SETTINGS + (CONFIG_PROFILES - 1) * MAX_BODY_PROFILE + PHRASES_MAX * 6 + \
                  3 * 2 * PHRASES_BYTES_MAX)

static httpd_handle_t s_httpd;

/* What the setup screen shows, kept for a second ACT_PROV_START and for an
 * erase, which puts the screen up again without its Back button. */
static prov_info_t s_info;

/* Portal lifecycle, shared between provisioning_start and provisioning_stop so
 * the AP->STA switch can happen in place (no reboot -- see provisioning_stop). */
static bool          s_started;    /* the portal is up */
/* The same server, run on the home network once the device has joined it: the
 * settings page. Saving there needs the PIN shown on the device's Wi-Fi screen,
 * because anyone on the LAN can reach the page. */
static bool          s_lan;
static esp_netif_t  *s_ap_netif;   /* the SoftAP netif, destroyed on stop */
static volatile bool s_dns_stop;   /* asks the dns task to close and exit */

/* ------------------------------------------------------------------ page */

/* The page starts with its mode on the <html> tag, sent ahead of the page
 * itself, so the script knows which view to show before it draws anything: the
 * settings on the setup hotspot, the PIN step first on the home network.
 *
 * The page is main/settings_page.html, embedded as it is (EMBED_FILES in
 * CMakeLists.txt): one file with its script and stylesheet inline, built from
 * the Svelte app in frontend/ by `bun run build` there, which tools/idf.sh and
 * CI run before every firmware build. It is not in git. */
static const char PAGE_TOP_AP[]  = "<!doctype html><html lang=en class=ap>";
static const char PAGE_TOP_LAN[] = "<!doctype html><html lang=en class=lan>";

extern const char PAGE_FORM[] asm("_binary_settings_page_html_start");
extern const char PAGE_FORM_END[] asm("_binary_settings_page_html_end");

/* The result pages share this head, sent ahead of each one's own title and
 * text. The check mark is drawn by the stylesheet: no images, no fonts, since
 * the phone on the hotspot has no internet. */
static const char PAGE_MSG_TOP[] =
    "<!doctype html><html lang=en><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<style>body{margin:0;padding:72px 24px;background:#000;color:#FFF8EE;text-align:center;"
    "font:500 17px/1.5 ui-rounded,'SF Pro Rounded','Google Sans Flex','Google Sans',Nunito,"
    "system-ui,-apple-system,'Segoe UI',Roboto,sans-serif}"
    "main{display:block;max-width:400px;margin:0 auto}"
    "h1{margin:24px 0 8px;font-size:30px;line-height:1.2}p{margin:0 0 12px;color:#9E9E9E}"
    "i{display:block;position:relative;width:64px;height:64px;margin:0 auto;border-radius:50%;"
    "background:#34D399}"
    "i:after{content:'';position:absolute;left:24px;top:14px;width:12px;height:26px;"
    "border:solid #022C22;border-width:0 5px 5px 0;transform:rotate(45deg)}"
    "a{display:block;margin-top:32px;padding:16px;border-radius:28px;background:#2E3034;"
    "color:#FFF8EE;font-weight:700;text-decoration:none}"
    "a:focus{outline:2px solid #34D399;outline-offset:2px}</style>";

static const char PAGE_SAVED[] =
    "<title>Saved</title><main><i></i><h1>Saved</h1>"
    "<p>The device is joining your network, and this hotspot is going away.</p>"
    "<p>To change a setting later, open Settings, then Wi-Fi, on the device. It shows the "
    "settings page's address and its PIN.</p></main>";

static const char PAGE_SAVED_LAN[] =
    "<title>Saved</title><main><i></i><h1>Saved</h1>"
    "<p>The device is using the new settings now.</p><a href=/>Back to settings</a></main>";

static const char PAGE_SAVED_LAN_NET[] =
    "<title>Saved</title><main><i></i><h1>Saved</h1>"
    "<p>The device is joining the new Wi-Fi network, so this page will stop responding.</p>"
    "<p>If it cannot join, open Settings, then Wi-Fi, on the device and start its setup "
    "hotspot.</p></main>";

static const char PAGE_ERASED_LAN[] =
    "<title>Erased</title><main><i></i><h1>Erased</h1>"
    "<p>The stored Wi-Fi and API credentials and the Bluetooth pairings are gone.</p>"
    "<p>The device is opening its setup hotspot. Join it to set the device up again.</p></main>";

static const char PAGE_ERASED[] =
    "<title>Erased</title><main><i></i><h1>Erased</h1>"
    "<p>The stored Wi-Fi and API credentials and the Bluetooth pairings are gone.</p>"
    "<p>This hotspot stays up, so you can set the device up again.</p>"
    "<a href=/>Set it up again</a></main>";

/* ------------------------------------------------------------------ scan */

#define MAX_APS 20
#define SCAN_RECORDS 40

typedef struct {
    char ssid[33];
    bool secure;
    int8_t rssi;
} ap_entry_t;

static ap_entry_t s_aps[MAX_APS];
static size_t s_ap_count;

/* Scanned ONCE, before the access point is serving anyone. A scan makes the
 * radio hop channels, which would drop the very phone that asked for it, so
 * there is no rescan button: if a network is missing, the user types it. */
static void scan_networks(void)
{
    const wifi_scan_config_t cfg = {.show_hidden = false};
    if (esp_wifi_scan_start(&cfg, true) != ESP_OK) {
        ESP_LOGW(TAG, "scan failed; the user can still type a network name");
        return;
    }

    uint16_t n = SCAN_RECORDS;
    wifi_ap_record_t *recs = calloc(SCAN_RECORDS, sizeof(wifi_ap_record_t));
    if (recs == NULL || esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) {
        free(recs);
        return;
    }

    for (uint16_t i = 0; i < n && s_ap_count < MAX_APS; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (ssid[0] == '\0') {
            continue; /* hidden */
        }
        /* The air is full of duplicates: mesh nodes, repeaters, both bands.
         * Keep the strongest sighting of each name. */
        bool dup = false;
        for (size_t j = 0; j < s_ap_count; j++) {
            if (strcmp(s_aps[j].ssid, ssid) == 0) {
                if (recs[i].rssi > s_aps[j].rssi) {
                    s_aps[j].rssi = recs[i].rssi;
                }
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        snprintf(s_aps[s_ap_count].ssid, sizeof(s_aps[s_ap_count].ssid), "%s", ssid);
        s_aps[s_ap_count].rssi   = recs[i].rssi;
        s_aps[s_ap_count].secure = recs[i].authmode != WIFI_AUTH_OPEN;
        s_ap_count++;
    }
    free(recs);

    /* Strongest first: the network you are standing next to should be at top. */
    for (size_t i = 1; i < s_ap_count; i++) {
        const ap_entry_t k = s_aps[i];
        size_t j = i;
        while (j > 0 && s_aps[j - 1].rssi < k.rssi) {
            s_aps[j] = s_aps[j - 1];
            j--;
        }
        s_aps[j] = k;
    }

    ESP_LOGI(TAG, "scan found %u networks", (unsigned)s_ap_count);
}

/* ------------------------------------------------------------------ http */

/* Every page goes out in pieces straight from flash: a head, then the body.
 * The page carries a Wi-Fi password field; keep it out of any cache. */
static esp_err_t send_page(httpd_req_t *req, const char *top, const char *body, ssize_t len)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send_chunk(req, top, HTTPD_RESP_USE_STRLEN);
    httpd_resp_send_chunk(req, body, len);
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t send_form(httpd_req_t *req)
{
    return send_page(req, s_lan ? PAGE_TOP_LAN : PAGE_TOP_AP, PAGE_FORM, PAGE_FORM_END - PAGE_FORM);
}

/* A result page: one of the PAGE_SAVED / PAGE_ERASED bodies under the shared head. */
static esp_err_t send_result(httpd_req_t *req, const char *body)
{
    return send_page(req, PAGE_MSG_TOP, body, HTTPD_RESP_USE_STRLEN);
}

/* A short JSON answer with a status of its own, for the page's script. */
static void send_json(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, json);
}

/* Serves the form for every GET, whatever the path. Android probes
 * /generate_204, Apple probes /hotspot-detect.html, Windows /connecttest.txt;
 * answering all of them with HTML rather than a 204 is what makes the phone
 * pop the "sign in to network" sheet. */
/* A request has come in. While the chip may sleep Wi-Fi listens to one beacon
 * in three, and the access point held this request's first packet until one
 * of them; for the next half minute it listens to every beacon, so that the
 * rest of the page comes as fast as ever (net_wifi.h). Every handler says so
 * first, the ones that then refuse for want of the PIN too: the page that
 * asks for the PIN is a page like the rest. A connection that sends no
 * request (a port scan) does not count, nor a request that the server turns
 * away before any handler. On the server's task, which may wait for the
 * Wi-Fi task as its handlers wait for the store. */
static void request_seen(void) { net_wifi_ps_page(); }

static esp_err_t get_any(httpd_req_t *req)
{
    request_seen();
    /* A phone decides it is behind a captive portal by fetching a known URL and
     * checking it got the expected answer. Apple wants a page titled "Success",
     * Android wants a bare 204, Windows wants "Microsoft Connect Test".
     *
     * Answering all of them with our form gives the right verdict but the wrong
     * behaviour: iOS marks the network as captive and then waits to be
     * redirected. A 302 to the portal is what actually opens the sheet. */
    if (s_lan) {
        /* On the home network there is no captive portal to trigger. The page
         * itself is the same for everyone and holds no settings: it asks for
         * the PIN, and only /unlock hands the settings over. */
        return send_form(req);
    }

    char host[64] = {0};
    httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));

    if (strcmp(host, AP_IP) != 0) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://" AP_IP "/");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send(req, NULL, 0);
        ESP_LOGD(TAG, "probe for \"%s\" -> 302", host);
        return ESP_OK;
    }
    return send_form(req);
}

/* [{"s":"name","p":1},...] — `p` is protected, i.e. show a padlock.
 * Each SSID goes through json_escape(): those 32 bytes came off the air. */
static esp_err_t get_scan(httpd_req_t *req)
{
    request_seen();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    httpd_resp_sendstr_chunk(req, "[");
    for (size_t i = 0; !s_lan && i < s_ap_count; i++) {
        char esc[sizeof(s_aps[i].ssid) * 2 + 1];
        if (json_escape(s_aps[i].ssid, strlen(s_aps[i].ssid), esc, sizeof(esc)) < 0) {
            continue; /* unrepresentable; drop it rather than emit broken JSON */
        }
        char item[sizeof(esc) + 32];
        snprintf(item, sizeof(item), "%s{\"s\":\"%s\",\"p\":%d}", i ? "," : "", esc,
                 s_aps[i].secure ? 1 : 0);
        httpd_resp_sendstr_chunk(req, item);
    }
    httpd_resp_sendstr_chunk(req, "]");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

/* Scratch for handlers that need the stored configuration. File-scope rather
 * than a local: the struct is ~700 bytes, too much for the httpd task's
 * stack alongside everything else post_save holds. esp_http_server runs every
 * handler on its single server task, so nothing races it. It briefly holds
 * both secrets, hence the wipe after every use. */
static app_config_t s_stored;

/* The preferences a save brought (an imported settings file), until the state
 * machine takes them (provisioning_take_prefs). The httpd task writes them
 * and the state machine's reads them, so under a lock. */
static portMUX_TYPE s_prefs_lock = portMUX_INITIALIZER_UNLOCKED;
static ui_prefs_t s_prefs;
static uint32_t s_prefs_erase; /* config_erase_count() at the save that brought them */
static bool s_prefs_held;

/* Holds *p for the state machine, stamped with the store's erase count as the
 * save found it, or drops what is held, given NULL. */
static void hold_prefs(const ui_prefs_t *p, uint32_t erase_count)
{
    taskENTER_CRITICAL(&s_prefs_lock);
    if (p != NULL) {
        s_prefs = *p;
        s_prefs_erase = erase_count;
    }
    s_prefs_held = p != NULL;
    taskEXIT_CRITICAL(&s_prefs_lock);
}

bool provisioning_take_prefs(ui_prefs_t *out, uint32_t *erase_count)
{
    taskENTER_CRITICAL(&s_prefs_lock);
    const bool held = s_prefs_held;
    if (held) {
        *out = s_prefs;
        *erase_count = s_prefs_erase;
    }
    s_prefs_held = false;
    taskEXIT_CRITICAL(&s_prefs_lock);
    return held;
}

/* One "key":"value", pair. A value that cannot be escaped into the buffer
 * becomes "", which the page treats the same as nothing-stored. */
#define CFG_ESC_SLICE 64
static void send_cfg_field(httpd_req_t *req, const char *key, const char *val)
{
    /* Escaped a slice at a time, as the phrases are (send_phrases): json_escape
     * maps every byte on its own, so nothing can fail to fit and go as "" --
     * which for the key would be worse than wrong: a page that saved it back
     * would delete the key. The slice is wiped after: it held the key. */
    char esc[CFG_ESC_SLICE * 6 + 1];
    httpd_resp_sendstr_chunk(req, "\"");
    httpd_resp_sendstr_chunk(req, key);
    httpd_resp_sendstr_chunk(req, "\":\"");
    for (size_t at = 0, len = strlen(val); at < len; at += CFG_ESC_SLICE) {
        const size_t n = len - at < CFG_ESC_SLICE ? len - at : CFG_ESC_SLICE;
        if (json_escape(val + at, n, esc, sizeof(esc)) >= 0) {
            httpd_resp_sendstr_chunk(req, esc);
        }
    }
    httpd_resp_sendstr_chunk(req, "\",");
    memset(esc, 0, sizeof(esc));
}

#if CONFIG_VOCAKEY_ENABLE_BLE
/* The Bluetooth keyboard as the device's own Bluetooth screen sees it, for the
 * page's copy of that screen: {"on":1,"bonded":0,"st":1,"name":"VocaKey-A1B2"}.
 * `on` is the switch; `bonded`, a computer is paired; `st` is ble_kbd_status_t
 * -- 0 nothing, 1 a new computer may pair now, 2 a paired one is connected,
 * 3 switched on and it did not start;
 * `name`, what the computer's Bluetooth list calls the keyboard (letters,
 * digits and a hyphen: nothing to escape). `on` 0 or 1 says the switch has
 * just been thrown that way: the link follows a moment later, and the answer
 * should not say otherwise meanwhile. */
#define BT_JSON_CAP 64
static void bt_json(char *out, size_t cap, int on)
{
    char name[DEVNAME_CAP];
    net_device_name(name, sizeof(name));
    snprintf(out, cap, "{\"on\":%d,\"bonded\":%d,\"st\":%d,\"name\":\"%s\"}",
             on >= 0 ? on : ble_kbd_enabled() ? 1 : 0, ble_kbd_bonded() ? 1 : 0,
             (int)ble_kbd_status(), name);
}
#endif

/* What /config and /save need of PSRAM for as long as they run, and no
 * longer: the stored phrases (4 KB), and the form's body. */
static void *scratch(size_t size)
{
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
}

/* "phrases":["...",...] -- each escaped like every other value. A slice at
 * a time: json_escape() maps every byte on its own (a UTF-8 letter's bytes
 * pass through as they are), so a phrase escapes in pieces exactly as it
 * would whole, and no buffer has to hold the worst a whole one can grow to
 * (C0 bytes as \u00XX: none survive the tidying on save, but the store is
 * not the place to trust that). */
#define PHRASE_ESC_SLICE 64
static void send_phrases(httpd_req_t *req, phrases_t *ph)
{
    (void)config_load_phrases(ph, NULL); /* failure leaves none: "nothing stored" */
    httpd_resp_sendstr_chunk(req, ",\"phrases\":[");
    const char *t;
    size_t len;
    for (int i = 0; phrases_get(ph, i, &t, &len); i++) {
        httpd_resp_sendstr_chunk(req, i ? ",\"" : "\"");
        for (size_t at = 0; at < len; at += PHRASE_ESC_SLICE) {
            char esc[PHRASE_ESC_SLICE * 6 + 1];
            const size_t n = len - at < PHRASE_ESC_SLICE ? len - at : PHRASE_ESC_SLICE;
            if (json_escape(t + at, n, esc, sizeof(esc)) >= 0) {
                httpd_resp_sendstr_chunk(req, esc);
            }
        }
        httpd_resp_sendstr_chunk(req, "\"");
    }
    httpd_resp_sendstr_chunk(req, "]");
}

/* Stored values for the form to prefill, so reconfiguring one field does not
 * silently reset the rest to compiled-in defaults. The API key and the Wi-Fi
 * password among them, so the page can show them (the owner's choice): whoever
 * may have these could in any case point the endpoint at a server of their own
 * and receive the key with the next dictation. Every value was typed by a user
 * once, so it is escaped like the off-the-air SSIDs in /scan.
 *
 * Who may have them: anyone on the setup hotspot (its password, shown only on
 * the device, was the gate), and on the home network whoever sends /unlock
 * the PIN. */
static esp_err_t send_config(httpd_req_t *req)
{
    /* Before a byte goes out. Without it the answer would have to leave the
     * phrases out, and a page that then saved would delete them. */
    struct {
        phrases_t ph;
        stt_profile_t prof[CONFIG_PROFILES];
    } *sc = scratch(sizeof(*sc));
    if (sc == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The device is out of memory. Try again.");
        return ESP_OK;
    }
    /* The profiles too, all of them: one sent as empty would read as no
     * profile, and the page's next save would delete it. */
    for (int k = 0; k < CONFIG_PROFILES; k++) {
        if (config_load_profile(k, &sc->prof[k], NULL) != ESP_OK) {
            memset(sc, 0, sizeof(*sc));
            free(sc);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The device could not read its settings. Try again.");
            return ESP_OK;
        }
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    memset(&s_stored, 0, sizeof(s_stored));
    (void)config_load(&s_stored); /* failure leaves empty fields: "nothing stored" */

    httpd_resp_sendstr_chunk(req, "{");
    /* The device's name, "VocaKey-A1B2": the settings page names a settings
     * file after it. */
    char name[DEVNAME_CAP];
    net_device_name(name, sizeof(name));
    send_cfg_field(req, "id", name);
    send_cfg_field(req, "fw", esp_app_get_description()->version); /* release+githash */
    send_cfg_field(req, "ssid", s_stored.wifi_ssid);
    send_cfg_field(req, "layout", s_stored.kbd_layout);
    send_cfg_field(req, "pass", s_stored.wifi_pass);
    /* Profile 0 once more, under the names the single service had before
     * profiles: a page loaded from older firmware and unlocked after the
     * update reads only these, and saves them back as profile 0's (url, key,
     * ...). Without them it would save its defaults over the stored endpoint,
     * and the stored key would go with them to the default service. */
    const stt_profile_t *p0 = &sc->prof[0];
    send_cfg_field(req, "url", p0->url);
    send_cfg_field(req, "model", p0->model);
    send_cfg_field(req, "lang", p0->language);
    send_cfg_field(req, "key", p0->key);
    char flags[160];
    snprintf(flags, sizeof(flags),
             "\"sendkey\":%d,\"orient\":%d,\"unasked\":%d,\"saver\":%d,\"has_pass\":%d,\"lan\":%d,\"prof\":%d,"
             "\"insecure\":%d,\"has_key\":%d",
             (int)s_stored.send_key, (int)s_stored.orientation, s_stored.update_unasked ? 1 : 0,
             s_stored.battery_saver ? 1 : 0, s_stored.wifi_pass[0] ? 1 : 0, s_lan ? 1 : 0, s_stored.stt_profile,
             p0->insecure ? 1 : 0, p0->key[0] ? 1 : 0);
    memset(&s_stored, 0, sizeof(s_stored));
    httpd_resp_sendstr_chunk(req, flags);
    /* "profiles":[{...} x4]: profile 0's endpoint and model empty when it was
     * never given any (the page shows the defaults); another's endpoint empty
     * when it does not exist, or is too long for this firmware (a save leaves
     * such a one stored: save_form). Each wiped once sent: it holds a key. */
    httpd_resp_sendstr_chunk(req, ",\"profiles\":[");
    for (int k = 0; k < CONFIG_PROFILES; k++) {
        const stt_profile_t *p = &sc->prof[k];
        httpd_resp_sendstr_chunk(req, k ? ",{" : "{");
        send_cfg_field(req, "name", p->name);
        send_cfg_field(req, "url", p->url);
        send_cfg_field(req, "model", p->model);
        send_cfg_field(req, "lang", p->language);
        send_cfg_field(req, "key", p->key);
        char pf[40];
        snprintf(pf, sizeof(pf), "\"insecure\":%d,\"has_key\":%d}", p->insecure ? 1 : 0, p->key[0] ? 1 : 0);
        httpd_resp_sendstr_chunk(req, pf);
        memset(&sc->prof[k], 0, sizeof(sc->prof[k]));
    }
    httpd_resp_sendstr_chunk(req, "]");
    send_phrases(req, &sc->ph);
    memset(sc, 0, sizeof(*sc));
    free(sc);
    /* The preferences set on the device itself, which the page has no fields
     * for: a settings file holds them (and a save from one brings them back,
     * save_form). As stored: the screen saves a change a moment after it. */
    ui_prefs_t prefs;
    (void)config_load_ui_prefs(&prefs); /* failure leaves the defaults */
    char pj[96];
    snprintf(pj, sizeof(pj), ",\"prefs\":{\"bright\":%u,\"aon\":%u,\"dim\":%u,\"beep\":%u,\"ble\":%u}",
             prefs.brightness, prefs.always_on, prefs.dim_s, prefs.beep_volume, prefs.bluetooth);
    httpd_resp_sendstr_chunk(req, pj);
#if CONFIG_VOCAKEY_ENABLE_BLE
    /* The page shows its Bluetooth section only when this is here. */
    char bt[BT_JSON_CAP];
    bt_json(bt, sizeof(bt), -1);
    httpd_resp_sendstr_chunk(req, ",\"bt\":");
    httpd_resp_sendstr_chunk(req, bt);
#endif
    httpd_resp_sendstr_chunk(req, "}");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

/* On the home network the settings are not for anyone who can reach the
 * address: the network name, the endpoint (where your audio goes) and the
 * layout say more than a stranger needs, and a page from another site could
 * read them through DNS rebinding. The PIN gets them, from POST /unlock. */
static esp_err_t get_config(httpd_req_t *req)
{
    request_seen();
    if (s_lan) {
        send_json(req, "403 Forbidden", "{\"error\":\"pin\",\"lan\":1}");
        return ESP_OK;
    }
    return send_config(req);
}

/* A body that stops arriving is given up on after this many recv timeouts in a
 * row (recv_wait_timeout, 5 s, each): 10 s without a byte, 15 s when part of
 * it came with the headers (httpd hands those bytes over only once a recv for
 * the rest has timed out). httpd has a single worker, so until then nobody
 * else is served. A lost segment on a live Wi-Fi link is resent within a few
 * seconds, and the page's own requests (rq() in frontend/src/lib/net.ts) give up after 15 s:
 * a client that is still there gets the answer before it stops listening. */
#define BODY_STALLS 2

static esp_err_t read_body(httpd_req_t *req, char *buf, size_t cap, size_t *out_len)
{
    const size_t total = req->content_len;
    if (total == 0 || total >= cap) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t got = 0;
    int stalls = 0;
    while (got < total) {
        const int n = httpd_req_recv(req, buf + got, total - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++stalls >= BODY_STALLS) {
                ESP_LOGW(TAG, "request body stalled at %u of %u bytes; dropping the client", (unsigned)got,
                         (unsigned)total);
                memset(buf, 0, got); /* part of a PIN or a key, maybe */
                return ESP_ERR_TIMEOUT;
            }
            continue;
        }
        if (n <= 0) {
            memset(buf, 0, got);
            return ESP_FAIL;
        }
        stalls = 0;
        got += (size_t)n;
    }
    buf[got] = '\0';
    *out_len = got;
    return ESP_OK;
}

/* Answers a request whose body read_body() refused, and returns what its
 * handler returns. A stalled one gets ESP_FAIL, which closes the socket now:
 * on ESP_OK httpd would first spend another recv timeout reading what is left
 * of the body, still holding the worker. */
static esp_err_t body_refused(httpd_req_t *req, esp_err_t err)
{
    if (err == ESP_ERR_TIMEOUT) {
        httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "The form stopped arriving. Try again.");
        return ESP_FAIL;
    }
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "The form arrived empty or too large.");
    return ESP_OK;
}

/* Multipart fields are emitted verbatim. Keep user-provided strings to visible
 * ASCII so a CR/LF cannot add a field or header, and URLs cannot be malformed
 * into a surprising request. */
static bool printable_ascii(const char *s)
{
    for (; *s; s++) {
        if ((unsigned char)*s < 0x21 || (unsigned char)*s > 0x7e) {
            return false;
        }
    }
    return true;
}

static bool valid_stt_url(const char *url)
{
    return printable_ascii(url) &&
           (strncmp(url, "https://", 8) == 0 || strncmp(url, "http://", 7) == 0) &&
           strchr(url, '@') == NULL;
}

/* ------------------------------------------------------------------- PIN
 *
 * Anyone on the home network can reach the LAN settings page, so there the
 * settings are shown, saved and erased only for the PIN on the device's Wi-Fi
 * screen: whoever reads or changes the endpoint (and with it, where your audio
 * goes) must have seen the device. The page asks for the PIN first and sends
 * it to /unlock, which answers with the settings; /save and /erase check it
 * again on every request, so the page's own gate is a convenience and never
 * the protection.
 *
 * The PIN is drawn once and kept in NVS, so it survives restarts and a browser
 * can remember it. "Erase stored credentials" wipes it with everything else,
 * and the sheet's "New PIN" button replaces it. PIN_MAX_FAILS wrong guesses,
 * counted together across /unlock, /save, /erase and /bt, lock all four until
 * the sheet is next opened on the device, which bounds guessing at five tries
 * per visit to the device. A right PIN does not reset the count. Only the device
 * creates or replaces the PIN; the web server only reads it, so the two never
 * race to write one. */
#define PIN_LEN       6
#define PIN_MAX_FAILS 5

static portMUX_TYPE s_pin_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_pin[PIN_LEN + 1]; /* cached from NVS; "" until known */
static int  s_pin_fails;
static bool s_pin_locked;

static void pin_set_cached(const char *pin)
{
    taskENTER_CRITICAL(&s_pin_lock);
    snprintf(s_pin, sizeof(s_pin), "%s", pin);
    s_pin_fails  = 0;
    s_pin_locked = false;
    taskEXIT_CRITICAL(&s_pin_lock);
}

static void pin_draw(char pin[PIN_LEN + 1])
{
    for (int i = 0; i < PIN_LEN; i++) {
        pin[i] = (char)('0' + esp_random() % 10);
    }
    pin[PIN_LEN] = '\0';
}

void provisioning_pin(char *out, size_t cap)
{
    char pin[PIN_LEN + 2];
    if (config_load_lan_pin(pin, sizeof(pin)) != ESP_OK || strlen(pin) != PIN_LEN) {
        pin_draw(pin);
        if (config_save_lan_pin(pin) != ESP_OK) {
            ESP_LOGE(TAG, "could not store the PIN; it will change on restart");
        }
    }
    pin_set_cached(pin); /* also unlocks: someone is at the device */
    snprintf(out, cap, "%s", pin);
}

void provisioning_new_pin(char *out, size_t cap)
{
    char pin[PIN_LEN + 1];
    pin_draw(pin);
    if (config_save_lan_pin(pin) != ESP_OK) {
        ESP_LOGE(TAG, "could not store the new PIN; it will change on restart");
    }
    pin_set_cached(pin);
    ESP_LOGI(TAG, "new LAN settings PIN drawn");
    snprintf(out, cap, "%s", pin);
}

typedef enum { PIN_OK, PIN_WRONG, PIN_LOCKED } pin_verdict_t;

/* What a refused PIN is told, on every endpoint. The page shows these as they
 * are, so they say what to do on the device. */
static const char MSG_PIN_WRONG[]  = "Wrong PIN. Open Settings, then Wi-Fi, on the device to see it.";
static const char MSG_PIN_LOCKED[] = "Too many wrong PINs. Open Settings, then Wi-Fi, on the device, "
                                     "then enter the PIN again.";

/* Constant time over the PIN's digits, so response timing says nothing. A
 * wrong guess counts toward the lock whichever endpoint it came to; *left is
 * then how many more may follow before it locks. A guess while locked is not
 * compared at all, so it neither counts nor can succeed. */
static pin_verdict_t pin_try(const char *given, int *left)
{
    char pin[PIN_LEN + 1];
    bool locked;
    taskENTER_CRITICAL(&s_pin_lock);
    memcpy(pin, s_pin, sizeof(pin));
    locked = s_pin_locked;
    taskEXIT_CRITICAL(&s_pin_lock);
    *left = 0;

    if (pin[0] == '\0') {
        /* Not cached since boot: read what the device stored. If it never
         * drew one, nobody has seen a PIN, so nothing can match. */
        char stored[PIN_LEN + 2];
        if (config_load_lan_pin(stored, sizeof(stored)) == ESP_OK && strlen(stored) == PIN_LEN) {
            memcpy(pin, stored, sizeof(pin));
            taskENTER_CRITICAL(&s_pin_lock);
            if (s_pin[0] == '\0') {
                memcpy(s_pin, pin, sizeof(pin));
            }
            taskEXIT_CRITICAL(&s_pin_lock);
        }
    }

    bool ok = !locked && pin[0] != '\0' && strlen(given) == PIN_LEN;
    if (ok) {
        unsigned diff = 0;
        for (int i = 0; i < PIN_LEN; i++) {
            diff |= (unsigned)(pin[i] ^ given[i]);
        }
        ok = diff == 0;
    }
    if (ok) {
        return PIN_OK;
    }

    if (!locked) {
        taskENTER_CRITICAL(&s_pin_lock);
        if (++s_pin_fails >= PIN_MAX_FAILS) {
            s_pin_locked = true;
        }
        locked = s_pin_locked;
        *left  = locked ? 0 : PIN_MAX_FAILS - s_pin_fails;
        taskEXIT_CRITICAL(&s_pin_lock);
    }
    return locked ? PIN_LOCKED : PIN_WRONG;
}

/* The "pin" field of a form body, checked. Anything but six characters (or no
 * field at all) is a wrong guess like any other. */
static pin_verdict_t pin_from_body(const char *body, size_t len, int *left)
{
    char given[PIN_LEN + 2] = {0};
    if (form_get(body, len, "pin", given, sizeof(given)) <= 0) {
        given[0] = '\0';
    }
    return pin_try(given, left);
}

/* For /save and /erase. On failure, answers the request itself (403, the
 * message as plain text) and returns false. */
static bool pin_check(httpd_req_t *req, const char *body, size_t len)
{
    int left = 0;
    const pin_verdict_t v = pin_from_body(body, len, &left);
    if (v == PIN_OK) {
        return true;
    }
    ESP_LOGW(TAG, "settings change refused: %s",
             v == PIN_LOCKED ? "locked after wrong PINs" : "wrong PIN");
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, v == PIN_LOCKED ? MSG_PIN_LOCKED : MSG_PIN_WRONG);
    return false;
}

/* POST /unlock, body "pin=NNNNNN": the page's PIN step. The right PIN gets the
 * settings (the same JSON as /config on the hotspot); a wrong one gets 403
 * {"error":"pin","left":N}, and once locked, 403 {"error":"locked"}. The PIN
 * travels in the body, never in a URL, and nothing here may be cached. On the
 * setup hotspot there is no PIN, so this is simply /config. */
static esp_err_t post_unlock(httpd_req_t *req)
{
    request_seen();
    if (!s_lan) {
        return send_config(req);
    }
    static char body[64]; /* "pin=123456" and room to spare; httpd runs one handler at a time */
    size_t len = 0;
    const esp_err_t got = read_body(req, body, sizeof(body), &len);
    if (got != ESP_OK) {
        return body_refused(req, got);
    }
    int left = 0;
    const pin_verdict_t v = pin_from_body(body, len, &left);
    memset(body, 0, sizeof(body));
    if (v == PIN_OK) {
        ESP_LOGI(TAG, "settings page unlocked");
        return send_config(req);
    }
    ESP_LOGW(TAG, "unlock refused: %s", v == PIN_LOCKED ? "locked after wrong PINs" : "wrong PIN");
    if (v == PIN_LOCKED) {
        send_json(req, "403 Forbidden", "{\"error\":\"locked\"}");
    } else {
        char json[40];
        snprintf(json, sizeof(json), "{\"error\":\"pin\",\"left\":%d}", left);
        send_json(req, "403 Forbidden", json);
    }
    return ESP_OK;
}

/* POST /bt, body "do=WHAT" (with "pin=NNNNNN" on the home network): the
 * device's Bluetooth screen, worked from the page. Each control there acts at
 * once, as its twin on the device does, rather than waiting for Save:
 *
 *   status   nothing: only the answer, which the page asks for while it waits
 *            for a computer to pair or to come back
 *   on, off  the switch, stored and applied
 *   pair     opens pairing for BLE_PAIR_WINDOW_S, if Bluetooth is on
 *   forget   deletes every pairing
 *
 * The answer is the state afterwards, as in the settings JSON. On the home
 * network all of it is behind the PIN, the answer included: opening pairing
 * lets a computer in radio range become the keyboard's host, which is for
 * someone who has seen the device to decide. A wrong PIN counts toward the
 * lock like any other, so the page stops asking the moment one is refused. */
static esp_err_t post_bt(httpd_req_t *req)
{
    request_seen();
#if CONFIG_VOCAKEY_ENABLE_BLE
    static char body[64]; /* "do=forget&pin=123456"; httpd runs one handler at a time */
    size_t len = 0;
    const esp_err_t got = read_body(req, body, sizeof(body), &len);
    if (got != ESP_OK) {
        return body_refused(req, got);
    }
    if (s_lan && !pin_check(req, body, len)) {
        memset(body, 0, sizeof(body));
        return ESP_OK;
    }
    char what[8] = {0};
    if (form_get(body, len, "do", what, sizeof(what)) <= 0) {
        what[0] = '\0';
    }
    memset(body, 0, sizeof(body));

    int on = -1;
    if (strcmp(what, "on") == 0 || strcmp(what, "off") == 0) {
        on = what[1] == 'n';
        ui_set_bluetooth(on);
        ESP_LOGI(TAG, "Bluetooth switched %s from the settings page", on ? "on" : "off");
    } else if (strcmp(what, "pair") == 0) {
        if (ble_kbd_enabled()) {
            ble_kbd_open_pairing();
            ESP_LOGI(TAG, "pairing opened from the settings page");
        }
    } else if (strcmp(what, "forget") == 0) {
        ble_kbd_forget_all();
        ESP_LOGW(TAG, "paired computers forgotten from the settings page");
    } else if (strcmp(what, "status") != 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "The form arrived malformed.");
        return ESP_OK;
    }
    char json[BT_JSON_CAP];
    bt_json(json, sizeof(json), on);
    send_json(req, "200 OK", json);
#else
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "This firmware has no Bluetooth keyboard.");
#endif
    return ESP_OK;
}

/* What a save says of one transcription profile: each field's form_get()
 * result (FORMDEC_NOT_FOUND, FORMDEC_BAD, or its length). */
typedef struct {
    int name, url, model, lang, key, clear, ins;
} prof_sent_t;

/* A save's body, the phrases read from it, and room to decode one of them;
 * the profiles read from it, and room for one as stored. */
typedef struct {
    char body[MAX_BODY];
    phrases_t phrases;
    char raw[PHRASES_BYTES_MAX + 1];
    stt_profile_t prof[CONFIG_PROFILES];
    prof_sent_t sent[CONFIG_PROFILES];
    stt_profile_t stored;
} save_scratch_t;

/* Profile k's field of a save: "url" for profile 0, the name a single service
 * always had (so a page from before profiles still saves it), "url1".."url3"
 * for the others. */
static int form_get_k(const char *body, size_t len, const char *field, int k, char *out, size_t cap)
{
    char name[16];
    snprintf(name, sizeof(name), k ? "%s%d" : "%s", field, k);
    return form_get(body, len, name, out, cap);
}

/* Profile k as the save has it: pname, url, model, lang, clearkey, key,
 * insecure (each with k's suffix). */
static void profile_from_form(const char *body, size_t len, int k, stt_profile_t *p, prof_sent_t *f)
{
    memset(p, 0, sizeof(*p));
    char v[8];
    f->name  = form_get_k(body, len, "pname", k, p->name, sizeof(p->name));
    f->url   = form_get_k(body, len, "url", k, p->url, sizeof(p->url));
    f->model = form_get_k(body, len, "model", k, p->model, sizeof(p->model));
    f->lang  = form_get_k(body, len, "lang", k, p->language, sizeof(p->language));
    f->clear = form_get_k(body, len, "clearkey", k, v, sizeof(v));
    f->key   = form_get_k(body, len, "key", k, p->key, sizeof(p->key));
    /* "Accept any certificate": there only when switched on, as a checkbox
     * is. Absent -- switched off, or a page cached from older firmware --
     * means certificates are checked. On only as the page sends it, "1", and
     * only for an https:// endpoint: nothing else has a certificate to
     * accept. */
    f->ins = form_get_k(body, len, "insecure", k, v, sizeof(v));
    p->insecure = f->ins > 0 && strcmp(v, "1") == 0 && strncmp(p->url, "https://", 8) == 0;
}

/* The save names profile k (a page from before profiles names only profile
 * 0: the others stay as stored), and it deletes it (an empty endpoint, for
 * any but profile 0). */
static bool prof_named(const prof_sent_t *f) { return f->url != FORMDEC_NOT_FOUND; }
static bool prof_removed(int k, const prof_sent_t *f) { return k > 0 && f->url == 0; }
/* Its fields are looked at: named, and not deleted. */
static bool prof_kept(int k, const prof_sent_t *f) { return prof_named(f) && !prof_removed(k, f); }

static char s_refused[96];
static const char *in_profile(int k, const char *msg)
{
    snprintf(s_refused, sizeof(s_refused), "Profile %d: %s", k + 1, msg);
    return s_refused;
}

/* A value of profile k over its limit. Profile 0's are said as they always
 * were; another profile's with its number, as are the names. */
static const char *prof_too_long(int k, const prof_sent_t *f)
{
    const char *m = f->key == FORMDEC_BAD     ? "The API key is too long."
                    : f->url == FORMDEC_BAD   ? "The endpoint is too long."
                    : f->model == FORMDEC_BAD ? "The model name is too long."
                    : f->lang == FORMDEC_BAD  ? "The language code is too long."
                                              : NULL;
    if (m != NULL) {
        return k ? in_profile(k, m) : m;
    }
    return f->name == FORMDEC_BAD ? in_profile(k, "The name is too long.") : NULL;
}

/* A value of profile k the device cannot use. */
static const char *prof_invalid(int k, const stt_profile_t *p, const prof_sent_t *f)
{
    const char *m =
        f->url <= 0 || !valid_stt_url(p->url) ? "The endpoint must be an http:// or https:// address, with no spaces or @."
        /* It goes into a header as it is ("Bearer <key>"): a line break in it
         * would add a header of its own. No real key has a space either. */
        : f->key > 0 && !printable_ascii(p->key)      ? "The API key must have no spaces."
        : f->model <= 0 || !printable_ascii(p->model) ? "Enter a model name, with no spaces."
        : !printable_ascii(p->language)               ? "The language code must have no spaces, as in en or pt."
                                                      : NULL;
    if (m != NULL) {
        return k ? in_profile(k, m) : m;
    }
    /* The screens show it on one line */
    return sttprof_name_ok(p->name) ? NULL : in_profile(k, "The name must be on one line.");
}

/* What a save says of the rest: each field's form_get() (or form_get_uint())
 * result. */
typedef struct {
    int ssid, pass, layout, clearpass, unasked, saver, prof, ph;
    bool prefs_bad;
    size_t ph_need;
} save_sent_t;

/* Why the save cannot be stored, or NULL. The page shows it next to its Save
 * button, so it says which field. FORMDEC_BAD is in practice a value over its
 * limit (a browser escapes properly), and an SSID can be over 32 bytes in
 * fewer than 32 characters, so it must not be reported as a missing one.
 *
 * The layout: absent (an old cached form) or empty means the default;
 * anything else must name a layout this firmware ships. Storing an unknown
 * token would only surface as silently wrong typing much later.
 * tools/preview_portal.py answers with the same words; change both. */
static const char *save_refusal(const save_sent_t *f, const app_config_t *cfg, const save_scratch_t *sc)
{
    const char *r;
    if (f->ssid == FORMDEC_BAD) {
        return "The network name is too long.";
    }
    if (f->pass == FORMDEC_BAD) {
        return "The Wi-Fi password is too long.";
    }
    if ((r = prof_too_long(0, &sc->sent[0])) != NULL) {
        return r;
    }
    bool malformed = f->layout == FORMDEC_BAD || f->clearpass == FORMDEC_BAD || f->unasked == FORMDEC_BAD ||
                     f->saver == FORMDEC_BAD || f->prof == FORMDEC_BAD || f->prefs_bad;
    for (int k = 0; k < CONFIG_PROFILES; k++) {
        const prof_sent_t *s = &sc->sent[k];
        malformed |= prof_kept(k, s) && (s->clear == FORMDEC_BAD || s->ins == FORMDEC_BAD);
    }
    if (malformed) {
        return "The form arrived malformed.";
    }
    if (f->ph == PHRASES_TOO_LONG) {
        /* The page refuses this itself, with the same bar; what gets here is
         * a page without the script, or a field it could not read. */
        static char msg[80];
        if (f->ph_need > 0) {
            snprintf(msg, sizeof(msg), "The phrases take %u%% of their space. Shorten them to save.",
                     (unsigned)((f->ph_need * 100 + PHRASES_BYTES_MAX - 1) / PHRASES_BYTES_MAX));
        } else {
            snprintf(msg, sizeof(msg), "The phrases are too long together. Shorten them to save.");
        }
        return msg;
    }
    if (f->ssid <= 0) {
        return "Enter the name of the Wi-Fi network.";
    }
    if ((r = prof_invalid(0, &sc->prof[0], &sc->sent[0])) != NULL) {
        return r;
    }
    if (cfg->kbd_layout[0] != '\0' && keymap_by_name(cfg->kbd_layout) == NULL) {
        return "This firmware does not have that keyboard layout.";
    }
    for (int k = 1; k < CONFIG_PROFILES; k++) {
        const prof_sent_t *s = &sc->sent[k];
        if (prof_kept(k, s) &&
            ((r = prof_too_long(k, s)) != NULL || (r = prof_invalid(k, &sc->prof[k], s)) != NULL)) {
            return r;
        }
    }
    return NULL;
}

static esp_err_t save_form(httpd_req_t *req, save_scratch_t *sc);

static esp_err_t post_save(httpd_req_t *req)
{
    request_seen();
    /* Not on the stack: 26 KB of body (2.3 KB was already too much, with the
     * config below: it overflowed the httpd task stack and reset the board on
     * Save). Nor resident, as 2.3 KB once was: saves are rare, so the room
     * is PSRAM's only while one is read. */
    save_scratch_t *sc = scratch(sizeof(*sc));
    if (sc == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The device is out of memory. Try again.");
        return ESP_OK;
    }
    const esp_err_t ret = save_form(req, sc);
    memset(sc, 0, sizeof(*sc)); /* the body held both passwords, until save_form wiped it */
    free(sc);
    return ret;
}

static esp_err_t save_form(httpd_req_t *req, save_scratch_t *sc)
{
    /* static, not on the stack: a ~700-byte config. The AP serves one client
     * and httpd handles requests serially, so a single shared copy is safe. */
    static app_config_t cfg;
    /* The store's erase count as this save finds it: preferences the save
     * brings are stored against it (ui_set_prefs), so an erase after the save
     * and before they are applied drops them. */
    const uint32_t erase_at = config_erase_count();
    char *const body = sc->body;
    size_t len = 0;
    const esp_err_t got = read_body(req, body, MAX_BODY, &len);
    if (got != ESP_OK) {
        return body_refused(req, got);
    }

    if (s_lan && !pin_check(req, body, len)) {
        memset(body, 0, MAX_BODY);
        return ESP_OK;
    }

    memset(&cfg, 0, sizeof(cfg));

    /* form_get refuses to truncate: an over-long value is an error, not a
     * silently clipped credential that fails to authenticate later. */
    save_sent_t f = {0};
    f.ssid = form_get(body, len, "ssid", cfg.wifi_ssid, sizeof(cfg.wifi_ssid));
    f.pass = form_get(body, len, "pass", cfg.wifi_pass, sizeof(cfg.wifi_pass));
    f.layout = form_get(body, len, "layout", cfg.kbd_layout, sizeof(cfg.kbd_layout));
    char clearv[8];
    f.clearpass = form_get(body, len, "clearpass", clearv, sizeof(clearv));
    /* The transcription profiles: each named, or not, by its endpoint field */
    for (int k = 0; k < CONFIG_PROFILES; k++) {
        profile_from_form(body, len, k, &sc->prof[k], &sc->sent[k]);
    }
    /* The profile in use: the page sends it only when it was changed there,
     * "0".."3", and absent keeps what is stored -- the device changes it too
     * (Settings, Transcription), as it does "without asking" below. */
    unsigned prof_v = 0;
    f.prof = form_get_uint(body, len, "prof", CONFIG_PROFILES - 1, &prof_v);
    /* "Update firmware without asking": the page sends it only when it was
     * changed there, "1" or "0", and absent keeps what is stored. Not a
     * checkbox's absent-is-off: the device changes it too, and a tab opened
     * before it was switched off on the device would switch it on again with
     * its next save. */
    char unaskv[8];
    f.unasked = form_get(body, len, "unasked", unaskv, sizeof(unaskv));
    /* "Battery saver": as "unasked", and for its reason: sent only when it
     * was changed on the page, "1" or "0", and absent (also a page cached
     * from firmware without it) keeps what is stored. Anything else is a
     * malformed form. */
    unsigned saver = 0;
    f.saver = form_get_uint(body, len, "saver", 1, &saver);

    /* One digit of send_key_t. A missing or bogus value falls back to Enter,
     * which is what cfg was zeroed to -- a bad dropdown must not block saving
     * Wi-Fi credentials. */
    char skbuf[8] = {0};
    const int nsk = form_get(body, len, "sendkey", skbuf, sizeof(skbuf));
    char orbuf[8] = {0};
    const int nor = form_get(body, len, "orient", orbuf, sizeof(orbuf));
    /* ph0..ph9: tidied, the gaps closed, within their shared space
     * (core/phrases.c). None of them at all is a page from firmware without
     * phrases, or one that could not load them: what is stored stays. */
    f.ph = phrases_from_form(body, len, &sc->phrases, sc->raw, sizeof(sc->raw), &f.ph_need);
    /* The preferences set on the device itself (ui_prefs_t). Only a save from
     * an imported settings file sends them, and then all five; without them
     * they stay as they are. Whole numbers in their ranges, the dimming one of
     * the times the Display screen offers (ui_prefs_dim_offered): anything
     * else is a malformed form, not something to clamp, since the page checked
     * the file already. */
    static const struct {
        const char *name;
        unsigned max;
    } PREF_FIELDS[] = {
        {"bright", UI_PREFS_BRIGHTNESS_MAX}, {"aon", 1}, {"dim", UI_PREFS_DIM_MAX_S}, {"beep", 100}, {"ble", 1},
    };
    unsigned pv[5] = {0};
    _Static_assert(sizeof(PREF_FIELDS) / sizeof(PREF_FIELDS[0]) == 5, "one value per field");
    int prefs_sent = 0;
    for (int i = 0; i < 5; i++) {
        const int n = form_get_uint(body, len, PREF_FIELDS[i].name, PREF_FIELDS[i].max, &pv[i]);
        prefs_sent += n == 0;
        f.prefs_bad |= n == FORMDEC_BAD;
    }
    f.prefs_bad |= prefs_sent != 0 && prefs_sent != 5;
    f.prefs_bad |= prefs_sent == 5 && !ui_prefs_dim_offered(pv[2]);

    /* Wipe the body: it held both passwords, and the keys, in plaintext. */
    memset(body, 0, MAX_BODY);

    if (nsk > 0) {
        const int v = atoi(skbuf);
        if (v >= 0 && v < SEND_KEY_COUNT) {
            cfg.send_key = (send_key_t)v;
        }
    }
    /* Same rule: a missing or bogus value is the default (upright), never a
     * reason to refuse the save. A retired landscape value from a page cached
     * by older firmware becomes its portrait counterpart. */
    if (nor > 0) {
        cfg.orientation = config_orient_from_int(atoi(orbuf));
    }

    const char *refused = save_refusal(&f, &cfg, sc);
    if (refused != NULL) {
        memset(&cfg, 0, sizeof(cfg)); /* it holds both secrets */
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, refused);
        return ESP_OK;
    }

    /* The page fills in the stored keys and password, but a page without its
     * script, or one cached from firmware that never sent them, leaves them
     * empty: so an empty secret field means "keep what is stored", and the
     * page says "delete it" with clearkey / clearpass. Two rules on top:
     *  - a Wi-Fi password belongs to its network. If the SSID changed, empty
     *    means an open network, not the old network's password;
     *  - a profile's API key survives endpoint changes (one key often serves
     *    several OpenAI-compatible URLs). */
    memset(&s_stored, 0, sizeof(s_stored));
    (void)config_load(&s_stored);
    unsigned kept = 0;
    if (f.pass <= 0 && f.clearpass <= 0 && strcmp(cfg.wifi_ssid, s_stored.wifi_ssid) == 0) {
        memcpy(cfg.wifi_pass, s_stored.wifi_pass, sizeof(cfg.wifi_pass));
        kept |= CFGREAD_PASS;
    }
    /* A secret kept as stored but too long for this firmware to read (other
     * firmware wrote it) stays stored, unread, rather than becoming empty. Not
     * a key when its endpoint could not be read: this save names the
     * endpoint, and that key was for another one (core/cfgread.h). */
    cfg.unreadable = cfgread_page_keeps(s_stored.unreadable, kept);
    for (int k = 0; k < CONFIG_PROFILES; k++) {
        prof_sent_t *s = &sc->sent[k];
        if (!prof_named(s)) {
            continue;
        }
        stt_profile_t *p = &sc->prof[k];
        (void)config_load_profile(k, &sc->stored, NULL);
        if (prof_removed(k, s)) {
            /* A profile whose endpoint this firmware cannot read (a later
             * VocaKey's, longer) is sent to the page as none, so the page
             * sends it back empty: it stays stored, for the firmware that
             * wrote it, until the page gives the slot a profile of its own
             * (core/cfgread.h). */
            if (sc->stored.unreadable & CFGREAD_URL) {
                s->url = FORMDEC_NOT_FOUND;
            }
        } else {
            unsigned pkept = 0;
            if (s->key <= 0 && s->clear <= 0) {
                memcpy(p->key, sc->stored.key, sizeof(p->key));
                pkept |= CFGREAD_KEY;
            }
            /* The name: a page from before profiles has no field for it, and
             * keeps it as stored */
            if (s->name == FORMDEC_NOT_FOUND) {
                memcpy(p->name, sc->stored.name, sizeof(p->name));
                pkept |= CFGREAD_NAME;
            }
            p->unreadable = cfgread_page_keeps(sc->stored.unreadable, pkept);
        }
        memset(&sc->stored, 0, sizeof(sc->stored));
    }
    cfg.update_unasked = f.unasked == FORMDEC_NOT_FOUND ? s_stored.update_unasked : strcmp(unaskv, "1") == 0;
    cfg.battery_saver = f.saver == FORMDEC_NOT_FOUND ? s_stored.battery_saver : saver == 1;
    /* On the LAN, a new network means rejoining; anything else applies in place. */
    const bool wifi_changed = strcmp(cfg.wifi_ssid, s_stored.wifi_ssid) != 0 ||
                              strcmp(cfg.wifi_pass, s_stored.wifi_pass) != 0;
    memset(&s_stored, 0, sizeof(s_stored));

    /* Storage full is worth naming: trying again cannot help, and what fills
     * it may be another firmware's, which an install keeps and only Erase
     * device takes away. */
    static const char FULL[] = "The device's storage is full. Install VocaKey again with Erase device ticked.";

    /* The phrases first: they are read when one is typed, so storing them
     * changes nothing else, and a refusal here leaves the rest as it was.
     * They go as one NVS value: the old list or the new one, whole. (If the
     * settings below then fail, the page says so, and a second save stores
     * the same phrases again.) */
    if (f.ph == PHRASES_OK) {
        const esp_err_t stored = config_save_phrases(&sc->phrases);
        if (stored != ESP_OK) {
            memset(&cfg, 0, sizeof(cfg));
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                stored == ESP_ERR_NVS_NOT_ENOUGH_SPACE
                                    ? FULL
                                    : "The device could not store the phrases. Try again.");
            return ESP_OK;
        }
        ui_phrases_changed();
    }

    /* Then the profiles the save names (a deleted one first frees its room),
     * the rest of the settings, and which profile is in use: the one the page
     * chose, if it chose one, or the first if that one does not exist (any
     * more). The one in use being deleted puts the first in use by itself
     * (config_save_profile). */
    esp_err_t saved = ESP_OK;
    bool wrote = false; /* a profile was written to, or deleted: stored now, whatever follows */
    for (int k = CONFIG_PROFILES - 1; k > 0 && saved == ESP_OK; k--) {
        if (prof_removed(k, &sc->sent[k])) {
            saved = config_save_profile(k, &sc->prof[k]);
            wrote = true;
        }
    }
    for (int k = 0; k < CONFIG_PROFILES && saved == ESP_OK; k++) {
        if (prof_kept(k, &sc->sent[k])) {
            saved = config_save_profile(k, &sc->prof[k]);
            wrote = true;
        }
    }
    if (saved == ESP_OK) {
        saved = config_save(&cfg);
    }
    if (saved == ESP_OK && f.prof == 0) {
        saved = config_use_profile((int)prof_v, erase_at);
        if (saved == ESP_ERR_NOT_FOUND) {
            saved = config_use_profile(0, erase_at);
        }
        if (saved == ESP_ERR_INVALID_STATE) {
            saved = ESP_OK; /* erased since: nothing to put in use */
        }
    }
    if (saved != ESP_OK) {
        memset(&cfg, 0, sizeof(cfg));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            saved == ESP_ERR_NVS_NOT_ENOUGH_SPACE ? FULL
                                                                  : "The device could not store the settings. Try again.");
        /* Each profile is stored on its own, so the ones before the failure
         * are stored (a deleted one in use among them, which put profile 0 in
         * use): the state machine reads back what is, rather than go on with
         * a profile the store no longer has. The hotspot's are read back when
         * it closes, however it closes (ACT_PROV_STOP). */
        if (wrote && s_lan) {
            app_sm_post(EV_SETTINGS_CHANGED);
        }
        return ESP_OK;
    }
    memset(&cfg, 0, sizeof(cfg));

    /* The device's own preferences are not stored here: the screens own them.
     * They are held for the state machine, which applies this save once
     * nothing is in flight and hands them over then (app_sm.c). */
    if (prefs_sent == 5) {
        const ui_prefs_t p = {
            .brightness  = (uint8_t)pv[0],
            .always_on   = (uint8_t)pv[1],
            .dim_s       = (uint16_t)pv[2],
            .beep_volume = (uint8_t)pv[3],
            .bluetooth   = (uint8_t)pv[4],
        };
        hold_prefs(&p, erase_at);
    }

    if (s_lan) {
        if (wifi_changed) {
            send_result(req, PAGE_SAVED_LAN_NET);
        } else {
            send_result(req, PAGE_SAVED_LAN);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        app_sm_post(wifi_changed ? EV_NET_CHANGED : EV_SETTINGS_CHANGED);
        ESP_LOGI(TAG, "settings saved from the LAN%s", wifi_changed ? " (new network)" : "");
        return ESP_OK;
    }

    send_result(req, PAGE_SAVED);

    /* Let the response drain before the radio goes away. */
    vTaskDelay(pdMS_TO_TICKS(500));
    app_sm_post(EV_PROVISIONED);
    return ESP_OK;
}

static esp_err_t post_erase(httpd_req_t *req)
{
    request_seen();
    if (s_lan) {
        static char body[64];
        size_t len = 0;
        const esp_err_t got = read_body(req, body, sizeof(body), &len);
        if (got != ESP_OK) {
            return body_refused(req, got);
        }
        const bool ok = pin_check(req, body, len);
        memset(body, 0, sizeof(body));
        if (!ok) {
            return ESP_OK;
        }
        /* An imported file's preferences, not applied yet, are of the device
         * as it was: dropped first. Ones the state machine has taken already
         * carry the erase count of their save, and are refused by the store. */
        hold_prefs(NULL, 0);
        config_erase();
        ble_kbd_forget_all();
        pin_set_cached(""); /* the stored PIN went with the rest; the next look draws a new one */
        send_result(req, PAGE_ERASED_LAN);
        vTaskDelay(pdMS_TO_TICKS(500));
        /* Unprovisioned now: the hotspot is the only way back. */
        app_sm_post(EV_ENTER_SETUP);
        return ESP_OK;
    }

    hold_prefs(NULL, 0); /* as on the home network, above */
    config_erase();
    ble_kbd_forget_all(); /* a board being handed on must not keep typing to your computer */
    pin_set_cached("");
    /* If setup was entered from a working device its screen offers Back; there
     * is no network to go back to any more. */
    ui_show_setup(&s_info, false);
    send_result(req, PAGE_ERASED);
    /* Stay in setup: an erased device is unprovisioned, which is exactly what
     * the portal is for. Posting EV_PROVISIONED here would try to associate
     * with the credentials we just wiped and fall into the error state. The AP
     * stays up for reconfiguration; the next boot comes up unprovisioned. */
    return ESP_OK;
}

/* Not named httpd_start(): that is esp_http_server's own symbol, and shadowing
 * it here turns the call below into unbounded recursion. */
static esp_err_t start_http_server(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 7; /* exactly the seven registered below */
    cfg.lru_purge_enable = true;
    cfg.uri_match_fn     = httpd_uri_match_wildcard;
    /* The default 4 KB is not enough for post_save with a 2.3 KB body and
     * app_config_t past 700 bytes: the handler frame overflows the task stack
     * and the board resets on Save (looks like a power-off). Give it real
     * headroom; the buffers are also off the stack (see post_save), but a
     * comfortable stack is the belt to that brace. */
    cfg.stack_size = 8192;
    /* A short timeout, and read_body() giving up after BODY_STALLS of them,
     * keep a stalled client from holding the single worker. */
    cfg.recv_wait_timeout = 5;
    cfg.send_wait_timeout = 5;

    ESP_RETURN_ON_ERROR(httpd_start(&s_httpd, &cfg), TAG, "httpd");

    const httpd_uri_t save   = {.uri = "/save", .method = HTTP_POST, .handler = post_save};
    const httpd_uri_t erase  = {.uri = "/erase", .method = HTTP_POST, .handler = post_erase};
    const httpd_uri_t unlock = {.uri = "/unlock", .method = HTTP_POST, .handler = post_unlock};
    const httpd_uri_t bt     = {.uri = "/bt", .method = HTTP_POST, .handler = post_bt};
    const httpd_uri_t scan   = {.uri = "/scan", .method = HTTP_GET, .handler = get_scan};
    const httpd_uri_t conf   = {.uri = "/config", .method = HTTP_GET, .handler = get_config};
    const httpd_uri_t any    = {.uri = "/*", .method = HTTP_GET, .handler = get_any};
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &save), TAG, "uri save");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &erase), TAG, "uri erase");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &unlock), TAG, "uri unlock");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &bt), TAG, "uri bt");
    /* Registered before the wildcard handler: matching runs in registration
     * order, and the catch-all would happily swallow "/scan" and "/config". */
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &scan), TAG, "uri scan");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &conf), TAG, "uri config");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &any), TAG, "uri any");
    return ESP_OK;
}

void provisioning_lan_start(void)
{
    if (s_started || s_httpd != NULL) {
        return; /* setup's portal is up, or we already are */
    }
    s_lan = true;
    if (start_http_server() != ESP_OK) {
        ESP_LOGE(TAG, "LAN settings page failed to start");
        if (s_httpd != NULL) {
            httpd_stop(s_httpd);
            s_httpd = NULL;
        }
        s_lan = false;
        return;
    }
    ESP_LOGI(TAG, "settings page up on the LAN");
}

static void lan_stop(void)
{
    if (s_lan && s_httpd != NULL) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    s_lan = false;
}

/* ------------------------------------------------------------------- dns */

/* Answers every A query with our own address, so whatever hostname the phone
 * probes resolves here and the captive-portal sheet opens by itself. The
 * packet parsing lives in core/dnsreply.c, where it is fuzzed on the host —
 * this is untrusted input from anything that joins the setup AP. */
static void dns_task(void *arg)
{
    (void)arg;

    const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGE(TAG, "dns socket");
        vTaskDelete(NULL);
        return;
    }
    const struct sockaddr_in bind_addr = {
        .sin_family = AF_INET,
        .sin_port   = htons(DNS_PORT),
        .sin_addr   = {.s_addr = htonl(INADDR_ANY)},
    };
    if (bind(sock, (const struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        ESP_LOGE(TAG, "dns bind");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    /* A 1 s receive timeout so recvfrom returns periodically and the loop can
     * notice the stop signal. Without it the task would block forever and
     * provisioning_stop could not retire it when setup returns to STA. */
    const struct timeval rcv_to = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rcv_to, sizeof(rcv_to));

    static const uint8_t ap_ip[4] = {192, 168, 4, 1};
    uint8_t buf[256];
    for (;;) {
        if (s_dns_stop) {
            close(sock);
            vTaskDelete(NULL);
            return;
        }
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        const int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (n <= 0) {
            continue; /* timeout (re-check the stop flag) or a spurious wakeup */
        }
        const size_t reply = dns_build_reply(buf, (size_t)n, sizeof(buf), ap_ip);
        if (reply > 0) {
            sendto(sock, buf, reply, 0, (struct sockaddr *)&from, from_len);
        }
    }
}

/* -------------------------------------------------------------------- ap */

static void make_identity(prov_info_t *info)
{
    /* The device's name, which the Bluetooth keyboard has too. */
    _Static_assert(sizeof(info->ssid) >= DEVNAME_CAP, "the hotspot's SSID buffer is too small for the name");
    net_device_name(info->ssid, sizeof(info->ssid));

    /* A fresh password every boot, from the hardware RNG. It is displayed on
     * the screen, so there is no reason for it to be guessable or reused. */
    static const char digits[] = "0123456789";
    for (int i = 0; i < 8; i++) {
        info->pass[i] = digits[esp_random() % 10];
    }
    info->pass[8] = '\0';

    snprintf(info->url, sizeof(info->url), "http://%s", AP_IP);
}

esp_err_t provisioning_start(prov_info_t *info)
{
    /* ACT_PROV_START can fire more than once: the user taps Setup from the
     * idle screen, or from the error screen after a wrong password. Creating
     * the AP netif twice, re-binding the DNS socket, or starting an already
     * running HTTP server would each fail in its own way. (s_started lives at
     * file scope now, so provisioning_stop can clear it.) */
    if (s_started) {
        *info = s_info;
        ESP_LOGI(TAG, "setup already running");
        return ESP_OK;
    }

    /* The LAN settings server holds the port; the portal's own server replaces
     * it until the device is back on the network. */
    lan_stop();

    make_identity(info);

    /* We may be associated as a station already. Stop the radio before
     * switching modes; a running STA holds the netif we are about to replace. */
    esp_wifi_stop();
    /* Forget any prior STA run-state so the reconnect after save does a full
     * start rather than trying to re-associate on a stopped driver. */
    net_wifi_sta_forget();
    s_dns_stop = false; /* clear a stale stop from a previous portal session */

    s_ap_netif = esp_netif_create_default_wifi_ap();
    net_wifi_ensure_sta_netif();

    /* Hand the client a DNS server, namely us.
     *
     * ESP-IDF's SoftAP DHCP server does NOT offer one by default. Without it a
     * phone joins, gets an address, and has nowhere to resolve
     * captive.apple.com -- so its probe fails, no portal sheet appears, and the
     * DNS responder we so carefully fuzzed sits on port 53 with nobody asking
     * it anything. The network joins. The page never opens. */
    esp_netif_dns_info_t dns = {.ip = {.type = ESP_IPADDR_TYPE_V4}};
    dns.ip.u_addr.ip4.addr = esp_ip4addr_aton(AP_IP);

    /* DHCP is not running yet, so the stop is a no-op; set_dns_info refuses
     * while it runs, hence the ordering. */
    (void)esp_netif_dhcps_stop(s_ap_netif);
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns), TAG, "dns info");

    uint8_t offer_dns = 2; /* dhcps_offer_option: OFFER_DNS */
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                               &offer_dns, sizeof(offer_dns)),
                        TAG, "dhcps dns option");
    (void)esp_netif_dhcps_start(s_ap_netif);

    wifi_config_t wc = {0};
    /* wc.ap.ssid is 32 bytes with no room for a terminator, so copy by length
     * rather than let snprintf drop the last character. Bound strnlen by the
     * SOURCE size: bounding it by the 32-byte destination would read past the
     * end of the 24-byte prov_info_t field. */
    const size_t ssid_len = strnlen(info->ssid, sizeof(info->ssid));
    const size_t pass_len = strnlen(info->pass, sizeof(info->pass));
    memcpy(wc.ap.ssid, info->ssid, ssid_len);
    memcpy(wc.ap.password, info->pass, pass_len);
    wc.ap.ssid_len       = (uint8_t)ssid_len;
    wc.ap.channel        = AP_CHANNEL;
    wc.ap.max_connection = AP_MAX_CONN;
    /* WPA2 rather than an open network: the form carries the Wi-Fi password
     * and the API key in the clear over plain HTTP. */
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;

    /* APSTA, not AP: scanning needs the station interface. The STA side never
     * associates -- net_wifi.c gates that on s_want_connect. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "apsta mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &wc), TAG, "ap config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    /* The setup-time brownout hit exactly here: a phone joining the AP triggers
     * a TX burst that trips the AXP2101. Cap the power before anyone connects. */
    net_wifi_limit_tx_power();

    ESP_RETURN_ON_ERROR(start_http_server(), TAG, "http");
    xTaskCreatePinnedToCore(dns_task, "dns", 3072, NULL, 4, NULL, 0);

    s_started = true;
    s_info    = *info;

    /* The AP password is on the screen, for whoever is at the device. Not in
     * the log of a shipping build, whose console is a CDC interface of the
     * keyboard: the computer it is plugged into would read it, join the
     * hotspot, where the settings page asks for no PIN, and could switch on
     * "update without asking" there and then flash the device unseen
     * (docs/security.md). The API key is never logged. */
#if CONFIG_VOCAKEY_ENABLE_HID
    ESP_LOGI(TAG, "setup AP up: ssid=%s url=%s", info->ssid, info->url);
#else
    ESP_LOGI(TAG, "setup AP up: ssid=%s pass=%s url=%s", info->ssid, info->pass, info->url);
#endif
    return ESP_OK;
}

/* The scan runs on its own short-lived task. On the state machine's task it
 * blocked every event for the length of the scan -- about 5 s, measured -- so
 * Back, tapped right after setup opened, did nothing until the scan finished. */
static volatile bool s_scanning;
static SemaphoreHandle_t s_scan_done;

static void scan_task(void *arg)
{
    (void)arg;
    scan_networks();
    s_scanning = false;
    xSemaphoreGive(s_scan_done);
    vTaskDelete(NULL);
}

void provisioning_scan(void)
{
    /* Split out of provisioning_start so the caller can paint the setup screen
     * first: a full-channel scan takes seconds, and running it before the
     * screen switched made entering setup feel frozen. It starts right after
     * the screen is up, before any phone can have joined the AP, so the scan's
     * channel hopping disturbs no one. The /scan endpoint returns the result. */
    if (!s_started || s_scanning) {
        return;
    }
    if (s_scan_done == NULL) {
        s_scan_done = xSemaphoreCreateBinary();
        if (s_scan_done == NULL) {
            return;
        }
    }
    (void)xSemaphoreTake(s_scan_done, 0); /* drop a completion from a previous session */
    s_ap_count = 0;
    s_scanning = true;
    /* Core 0, with the radio it drives. */
    if (xTaskCreatePinnedToCore(scan_task, "wifi_scan", 4096, NULL, 4, NULL, 0) != pdPASS) {
        s_scanning = false;
        ESP_LOGW(TAG, "scan task failed to start; the user can still type a network name");
    }
}

void provisioning_stop(void)
{
    if (!s_started) {
        return;
    }

    /* Back may come while the scan is still running: end it, and wait for its
     * task to let go of the radio before the radio goes. */
    if (s_scanning) {
        (void)esp_wifi_scan_stop();
        if (xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(6000)) != pdTRUE) {
            ESP_LOGW(TAG, "scan did not finish; tearing down anyway");
        }
    }

    /* Tear the portal down so the radio can return to plain STA in place. We do
     * this instead of rebooting because esp_restart() powers this AXP2101 board
     * off (a software reset drops the rails) rather than restarting it. Order:
     * stop serving, retire the DNS task, stop the radio, then drop the AP netif.
     * net_wifi_sta_connect() runs next and does a clean STA start. */
    if (s_httpd != NULL) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }

    /* Ask the DNS task to exit and give it more than its 1 s recv timeout to
     * close the socket, so its port is free if setup is reopened later. */
    s_dns_stop = true;
    vTaskDelay(pdMS_TO_TICKS(1200));

    esp_wifi_stop();

    if (s_ap_netif != NULL) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }

    s_started = false;
    ESP_LOGI(TAG, "setup portal down; returning to station mode");
}
