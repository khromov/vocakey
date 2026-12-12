#include "config_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "core/sttprof.h"

_Static_assert(CONFIG_PROFILES == STTPROF_COUNT, "one count of profiles");

static const char *TAG = "config";

/* The project's old name, kept on purpose: renaming it would wipe the settings of boards in use. */
#define NS "taptalk"
#define K_SSID "ssid"
#define K_PASS "pass"
#define K_SENDKEY "sendkey"
#define K_ORIENT "orient"
#define K_KBD_LAYOUT "kbd_layout"
#define K_UPD_UNASKED "upd_unasked"
#define K_BATT_SAVER "batt_saver"
/* The transcription profiles' keys, and the index of the one in use, are
 * core/sttprof.c's: profile 0's are the ones a single service always had
 * ("apikey", "stt_url", ...). */
#define K_LAN_PIN "lan_pin"
/* The UI's own preferences. NVS keys are at most 15 characters. */
#define K_UI_BRIGHT "ui_bright"
#define K_UI_AON "ui_aon"
#define K_UI_DIM "ui_dim_s"
#define K_UI_BT "ui_bt"
#define K_UI_BEEP "ui_beep_vol"
/* The phrases: one blob, the list joined by '\n', which no phrase holds
 * (core/phrases.c tidies line breaks into spaces). */
#define K_PHRASES "phrases"

/* Optional developer convenience: if main/secrets.h exists it seeds NVS on
 * first boot, so a bench build skips the portal. It is gitignored and must
 * never be present in a tree used to cut a release binary. */
#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS_SEED 1
#endif

/* One lock for everything below that touches NVS. Created on first use, from
 * whichever task gets here first; the loser of a race to create it deletes its
 * own copy. */
static SemaphoreHandle_t s_lock;
static portMUX_TYPE s_lock_init = portMUX_INITIALIZER_UNLOCKED;

static void lock(void)
{
    SemaphoreHandle_t m = s_lock;
    if (m == NULL) {
        SemaphoreHandle_t fresh = xSemaphoreCreateMutex();
        configASSERT(fresh != NULL);
        taskENTER_CRITICAL(&s_lock_init);
        if (s_lock == NULL) {
            s_lock = fresh;
            fresh  = NULL;
        }
        m = s_lock;
        taskEXIT_CRITICAL(&s_lock_init);
        if (fresh != NULL) {
            vSemaphoreDelete(fresh);
        }
    }
    xSemaphoreTake(m, portMAX_DELAY);
}

static void unlock(void) { xSemaphoreGive(s_lock); }

/* Wipes of the store since power-on (config_erase_count()). Written under the
 * lock. */
static volatile uint32_t s_erase_count;

/* The phrases' generation (config_each_phrase()): up with every save of them
 * and every erase. Under the lock. */
static uint32_t s_phrases_gen;

orient_t config_orient_from_int(int value)
{
    switch (value) {
    case ORIENT_FLIPPED:
    case ORIENT_LEGACY_LANDSCAPE_FLIPPED: return ORIENT_FLIPPED;
    case ORIENT_AUTO:                     return ORIENT_AUTO;
    case ORIENT_UPRIGHT:
    case ORIENT_LEGACY_LANDSCAPE:
    default:                              return ORIENT_UPRIGHT;
    }
}

/* A string field into out; `field` (CFGREAD_*) goes into *unreadable when the
 * stored value is one this firmware cannot hold. An install from the browser
 * keeps NVS, so it can hold what other firmware wrote under this namespace
 * (TapTalk's, a later VocaKey's with more room). Such a value is not an error,
 * which would stop the boot, and not "unset" either, which would put a default
 * in its place: the caller learns which, and a save leaves it as it is
 * (core/cfgread.h). In IDF 6.1.1 only a value longer than the field gets here
 * (INVALID_LENGTH): a value of another type reads as not found, so as unset.
 * TYPE_MISMATCH is taken the same way, should a later IDF report it. */
static esp_err_t get_str(nvs_handle_t h, const char *key, char *out, size_t cap, unsigned field,
                         unsigned *unreadable)
{
    size_t len = cap;
    const esp_err_t err = nvs_get_str(h, key, out, &len);
    if (err == ESP_OK) {
        return ESP_OK;
    }
    out[0] = '\0';
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err == ESP_ERR_NVS_INVALID_LENGTH || err == ESP_ERR_NVS_TYPE_MISMATCH) {
        ESP_LOGW(TAG, "stored %s unreadable (%s): not used, and kept as stored", key, esp_err_to_name(err));
        *unreadable |= field;
        return ESP_OK;
    }
    return err;
}

/* What save_locked() writes for a string field: nothing for one that could
 * not be read and is still empty (cfgread_save_keeps). */
static esp_err_t set_str(nvs_handle_t h, const char *key, const char *value, unsigned field, unsigned unreadable)
{
    return cfgread_save_keeps(unreadable, field, value) ? ESP_OK : nvs_set_str(h, key, value);
}

static esp_err_t save_locked(const app_config_t *cfg);
static esp_err_t save_profile_locked(int k, const stt_profile_t *p);

/* What "Accept any certificate" is stored as: a fingerprint of the endpoint
 * (FNV-1a), never 0, which stands for off. */
static uint32_t endpoint_tag(const char *url)
{
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        h = (h ^ *p) * 16777619u;
    }
    return h != 0 ? h : 1;
}

/* Profile k from an open handle into *p (all of it zeroed first). */
static esp_err_t load_profile_h(nvs_handle_t h, int k, stt_profile_t *p)
{
    memset(p, 0, sizeof(*p));
    const sttprof_keys_t *key = sttprof_keys(k);
    unsigned un = 0;
    esp_err_t err = get_str(h, key->name, p->name, sizeof(p->name), CFGREAD_NAME, &un);
    if (err == ESP_OK) err = get_str(h, key->url, p->url, sizeof(p->url), CFGREAD_URL, &un);
    if (err == ESP_OK) err = get_str(h, key->model, p->model, sizeof(p->model), CFGREAD_MODEL, &un);
    if (err == ESP_OK) err = get_str(h, key->lang, p->language, sizeof(p->language), CFGREAD_LANG, &un);
    if (err == ESP_OK) err = get_str(h, key->key, p->key, sizeof(p->key), CFGREAD_KEY, &un);
    /* A key is for the endpoint it was stored with: with that endpoint
     * unknown, it is not used, shown or saved anywhere else. */
    p->unreadable = cfgread_withhold(un);
    if (p->unreadable & CFGREAD_KEY) {
        memset(p->key, 0, sizeof(p->key));
    }
    /* On only for the endpoint it was turned on for. Absent on a device set
     * up before the switch existed: certificates are checked, as they always
     * were. */
    uint32_t any_cert = 0;
    (void)nvs_get_u32(h, key->cert, &any_cert);
    p->insecure = any_cert != 0 && !(p->unreadable & CFGREAD_URL) && any_cert == endpoint_tag(config_stt_url(p));
    return err;
}

/* Whether profile k exists, from an open handle: profile 0 always; another
 * while an endpoint is stored for it (readable here or not). */
static bool profile_used_h(nvs_handle_t h, int k)
{
    size_t len = 0;
    return k == 0 || (nvs_get_str(h, sttprof_keys(k)->url, NULL, &len) == ESP_OK && len > 1);
}

/* The profile in use, as stored: profile 0 when the stored one does not
 * exist (or the index is not one). */
static int in_use_h(nvs_handle_t h)
{
    uint8_t k = 0;
    (void)nvs_get_u8(h, STTPROF_KEY_IN_USE, &k);
    unsigned used = 0;
    for (int j = 0; j < CONFIG_PROFILES; j++) {
        used |= profile_used_h(h, j) ? 1u << j : 0;
    }
    return sttprof_in_use(k, used);
}

static esp_err_t load_locked(app_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));

    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "no stored configuration");
    } else if (err != ESP_OK) {
        return err;
    } else {
        unsigned un = 0;
        err = get_str(h, K_SSID, cfg->wifi_ssid, sizeof(cfg->wifi_ssid), CFGREAD_SSID, &un);
        if (err == ESP_OK) err = get_str(h, K_PASS, cfg->wifi_pass, sizeof(cfg->wifi_pass), CFGREAD_PASS, &un);
        if (err == ESP_OK) {
            err = get_str(h, K_KBD_LAYOUT, cfg->kbd_layout, sizeof(cfg->kbd_layout), CFGREAD_LAYOUT, &un);
        }
        if (err == ESP_OK) {
            cfg->stt_profile = in_use_h(h);
            err = load_profile_h(h, cfg->stt_profile, &cfg->stt);
        }
        cfg->unreadable = un | cfg->stt.unreadable;

        /* Absent on a device provisioned before Send existed: fall back to a
         * bare Enter, and ignore a corrupt value the same way. */
        uint8_t sk = SEND_KEY_ENTER;
        if (nvs_get_u8(h, K_SENDKEY, &sk) != ESP_OK || sk >= SEND_KEY_COUNT) {
            sk = SEND_KEY_ENTER;
        }
        cfg->send_key = (send_key_t)sk;

        /* Absent means upright; a legacy landscape value becomes its portrait
         * counterpart here, so nothing downstream ever sees one. */
        uint8_t orient = ORIENT_UPRIGHT;
        if (nvs_get_u8(h, K_ORIENT, &orient) != ESP_OK) {
            orient = ORIENT_UPRIGHT;
        }
        cfg->orientation = config_orient_from_int(orient);

        /* Absent on a device set up before the switch existed: asked first. */
        uint8_t unasked = 0;
        (void)nvs_get_u8(h, K_UPD_UNASKED, &unasked);
        cfg->update_unasked = unasked == 1;

        /* Absent on a device set up before the switch existed: off, and the
         * chip never sleeps, as it never did. */
        uint8_t saver = 0;
        (void)nvs_get_u8(h, K_BATT_SAVER, &saver);
        cfg->battery_saver = saver == 1;

        nvs_close(h);
        ESP_RETURN_ON_ERROR(err, TAG, "load");
    }

#ifdef HAVE_SECRETS_SEED
    if (!config_is_provisioned(cfg) && sizeof(VOCAKEY_WIFI_SSID) > 1 &&
        strcmp(VOCAKEY_WIFI_SSID, "your-ssid") != 0) {
        ESP_LOGW(TAG, "seeding NVS from main/secrets.h (development build)");
        snprintf(cfg->wifi_ssid, sizeof(cfg->wifi_ssid), "%s", VOCAKEY_WIFI_SSID);
        snprintf(cfg->wifi_pass, sizeof(cfg->wifi_pass), "%s", VOCAKEY_WIFI_PASSWORD);
        if (strcmp(VOCAKEY_OPENAI_API_KEY, "sk-...") != 0) {
            snprintf(cfg->stt.key, sizeof(cfg->stt.key), "%s", VOCAKEY_OPENAI_API_KEY);
        }
        (void)save_locked(cfg);
        if (cfg->stt_profile == 0) {
            (void)save_profile_locked(0, &cfg->stt);
        }
    }
#endif

    char masked[24];
    config_mask_key(cfg->stt.key, masked, sizeof(masked));
    ESP_LOGI(TAG, "ssid=%s profile=%d stt_url=%s%s stt_model=%s language=%s layout=%s api_key=%s",
             cfg->wifi_ssid[0] ? cfg->wifi_ssid : "<unset>", cfg->stt_profile + 1,
             cfg->unreadable & CFGREAD_URL ? "<unreadable>" : config_stt_url(&cfg->stt),
             cfg->stt.insecure ? " (any certificate)" : "", config_stt_model(&cfg->stt),
             cfg->stt.language[0] ? cfg->stt.language : "<auto>", config_kbd_layout(cfg), masked);
    return ESP_OK;
}

esp_err_t config_load(app_config_t *cfg)
{
    lock();
    const esp_err_t err = load_locked(cfg);
    unlock();
    return err;
}

static esp_err_t save_locked(const app_config_t *cfg)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NS, NVS_READWRITE, &h), TAG, "open rw");

    const unsigned un = cfg->unreadable;
    esp_err_t err = set_str(h, K_SSID, cfg->wifi_ssid, CFGREAD_SSID, un);
    if (err == ESP_OK) err = set_str(h, K_PASS, cfg->wifi_pass, CFGREAD_PASS, un);
    if (err == ESP_OK) err = set_str(h, K_KBD_LAYOUT, cfg->kbd_layout, CFGREAD_LAYOUT, un);
    if (err == ESP_OK) err = nvs_set_u8(h, K_SENDKEY, (uint8_t)cfg->send_key);
    if (err == ESP_OK) err = nvs_set_u8(h, K_ORIENT, (uint8_t)config_orient_from_int(cfg->orientation));
    if (err == ESP_OK) err = nvs_set_u8(h, K_UPD_UNASKED, cfg->update_unasked ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(h, K_BATT_SAVER, cfg->battery_saver ? 1 : 0);
    if (err == ESP_OK) err = nvs_commit(h);

    nvs_close(h);
    ESP_RETURN_ON_ERROR(err, TAG, "save");
    ESP_LOGI(TAG, "configuration saved");
    return ESP_OK;
}

esp_err_t config_save(const app_config_t *cfg)
{
    lock();
    const esp_err_t err = save_locked(cfg);
    unlock();
    return err;
}

esp_err_t config_update(config_edit_fn edit, void *arg, uint32_t erase_count)
{
    /* File scope, not the caller's stack: ~700 bytes, and it holds both
     * secrets while it is in use. The lock is what makes one copy enough. */
    static app_config_t cfg;
    lock();
    if (erase_count != s_erase_count) {
        unlock();
        ESP_LOGW(TAG, "setting not stored: the store was erased since it was set");
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = load_locked(&cfg);
    if (err == ESP_OK) {
        edit(&cfg, arg);
        err = save_locked(&cfg);
    }
    memset(&cfg, 0, sizeof(cfg));
    unlock();
    return err;
}

bool config_is_provisioned(const app_config_t *cfg) { return cfg->wifi_ssid[0] != '\0'; }

const char *config_stt_url(const stt_profile_t *p)
{
    return p->url[0] ? p->url : CONFIG_DEFAULT_STT_URL;
}

const char *config_stt_model(const stt_profile_t *p)
{
    return p->model[0] ? p->model : CONFIG_DEFAULT_STT_MODEL;
}

/* ------------------------------------------------------------- profiles */

static esp_err_t erase_key(nvs_handle_t h, const char *key)
{
    const esp_err_t err = nvs_erase_key(h, key);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

static esp_err_t save_profile_locked(int k, const stt_profile_t *p)
{
    if (k < 0 || k >= CONFIG_PROFILES) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NS, NVS_READWRITE, &h), TAG, "open rw");
    const sttprof_keys_t *key = sttprof_keys(k);
    esp_err_t err = ESP_OK;
    if (k > 0 && p->url[0] == '\0') {
        /* No endpoint: no profile. Every key goes, so that the room is free
         * again, and the one in use, if it was this, is profile 0 again: a
         * profile written here later must not come back in use by itself. */
        const char *keys[] = {key->name, key->url, key->model, key->lang, key->key, key->cert};
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]) && err == ESP_OK; i++) {
            err = erase_key(h, keys[i]);
        }
        uint8_t in_use = 0;
        if (err == ESP_OK && nvs_get_u8(h, STTPROF_KEY_IN_USE, &in_use) == ESP_OK && in_use == k) {
            err = nvs_set_u8(h, STTPROF_KEY_IN_USE, 0);
        }
    } else {
        const unsigned un = p->unreadable;
        err = set_str(h, key->name, p->name, CFGREAD_NAME, un);
        if (err == ESP_OK) err = set_str(h, key->url, p->url, CFGREAD_URL, un);
        if (err == ESP_OK) err = set_str(h, key->model, p->model, CFGREAD_MODEL, un);
        if (err == ESP_OK) err = set_str(h, key->lang, p->language, CFGREAD_LANG, un);
        if (err == ESP_OK) err = set_str(h, key->key, p->key, CFGREAD_KEY, un);
        /* The switch is stored for the endpoint it was turned on for: with that
         * endpoint kept unread, so is the switch. */
        if (err == ESP_OK && !cfgread_save_keeps(un, CFGREAD_URL, p->url)) {
            err = nvs_set_u32(h, key->cert, p->insecure ? endpoint_tag(config_stt_url(p)) : 0);
        }
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    ESP_RETURN_ON_ERROR(err, TAG, "save profile %d", k + 1);
    nvs_stats_t room = {0};
    (void)nvs_get_stats(NULL, &room);
    ESP_LOGI(TAG, "profile %d %s (NVS: %u of %u entries used)", k + 1, k > 0 && p->url[0] == '\0' ? "removed" : "saved",
             (unsigned)room.used_entries, (unsigned)room.total_entries);
    return ESP_OK;
}

esp_err_t config_load_profile(int k, stt_profile_t *p, bool *used)
{
    memset(p, 0, sizeof(*p));
    if (used != NULL) {
        *used = k == 0;
    }
    if (k < 0 || k >= CONFIG_PROFILES) {
        return ESP_ERR_INVALID_ARG;
    }
    lock();
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK; /* nothing stored: profile 0, empty, and no other */
    } else if (err == ESP_OK) {
        err = load_profile_h(h, k, p);
        if (used != NULL) {
            *used = sttprof_used(k, p->url, (p->unreadable & CFGREAD_URL) != 0);
        }
        nvs_close(h);
    }
    unlock();
    return err;
}

esp_err_t config_save_profile(int k, const stt_profile_t *p)
{
    lock();
    const esp_err_t err = save_profile_locked(k, p);
    unlock();
    return err;
}

esp_err_t config_use_profile(int k, uint32_t erase_count)
{
    if (k < 0 || k >= CONFIG_PROFILES) {
        return ESP_ERR_NOT_FOUND;
    }
    lock();
    if (erase_count != s_erase_count) {
        unlock();
        ESP_LOGW(TAG, "profile not put in use: the store was erased since it was chosen");
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = profile_used_h(h, k) ? nvs_set_u8(h, STTPROF_KEY_IN_USE, (uint8_t)k) : ESP_ERR_NOT_FOUND;
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    unlock();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "profile %d in use", k + 1);
    }
    return err;
}

const char *config_kbd_layout(const app_config_t *cfg)
{
    return cfg->kbd_layout[0] ? cfg->kbd_layout : "us";
}

/* ------------------------------------------------------------- UI prefs */

static ui_prefs_t clamp_ui_prefs(ui_prefs_t p)
{
    if (p.brightness > UI_PREFS_BRIGHTNESS_MAX) p.brightness = UI_PREFS_BRIGHTNESS_MAX;
    p.always_on = p.always_on ? 1 : 0;
    if (p.dim_s != UI_PREFS_DIM_NEVER) {
        if (p.dim_s < UI_PREFS_DIM_MIN_S) p.dim_s = UI_PREFS_DIM_MIN_S;
        if (p.dim_s > UI_PREFS_DIM_MAX_S) p.dim_s = UI_PREFS_DIM_MAX_S;
    }
    if (p.beep_volume > 100) p.beep_volume = 100;
    p.bluetooth = p.bluetooth ? 1 : 0;
    return p;
}

esp_err_t config_load_ui_prefs(ui_prefs_t *out)
{
    ui_prefs_t p = {
        .brightness  = UI_PREFS_DEFAULT_BRIGHTNESS,
        .always_on   = UI_PREFS_DEFAULT_ALWAYS_ON,
        .dim_s       = UI_PREFS_DEFAULT_DIM_S,
        .beep_volume = UI_PREFS_DEFAULT_BEEP_VOL,
        .bluetooth   = UI_PREFS_DEFAULT_BLUETOOTH,
    };
    *out = p;

    lock();
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        /* Each key on its own: a missing one keeps its default. */
        (void)nvs_get_u8(h, K_UI_BRIGHT, &p.brightness);
        (void)nvs_get_u8(h, K_UI_AON, &p.always_on);
        (void)nvs_get_u16(h, K_UI_DIM, &p.dim_s);
        (void)nvs_get_u8(h, K_UI_BEEP, &p.beep_volume);
        (void)nvs_get_u8(h, K_UI_BT, &p.bluetooth);
        nvs_close(h);
    }
    unlock();

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK; /* nothing stored yet: all defaults */
    }
    ESP_RETURN_ON_ERROR(err, TAG, "open ui prefs");
    *out = clamp_ui_prefs(p);
    return ESP_OK;
}

esp_err_t config_save_ui_prefs(const ui_prefs_t *prefs, uint32_t erase_count)
{
    const ui_prefs_t p = clamp_ui_prefs(*prefs);

    lock();
    if (erase_count != s_erase_count) {
        unlock();
        ESP_LOGW(TAG, "ui prefs not saved: the store was erased since they were set");
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, K_UI_BRIGHT, p.brightness);
        if (err == ESP_OK) err = nvs_set_u8(h, K_UI_AON, p.always_on);
        if (err == ESP_OK) err = nvs_set_u16(h, K_UI_DIM, p.dim_s);
        if (err == ESP_OK) err = nvs_set_u8(h, K_UI_BEEP, p.beep_volume);
        if (err == ESP_OK) err = nvs_set_u8(h, K_UI_BT, p.bluetooth);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    unlock();

    ESP_RETURN_ON_ERROR(err, TAG, "save ui prefs");
    ESP_LOGI(TAG, "ui prefs saved: brightness %u, always on %u, dim after %u s, beep %u%%, bluetooth %u",
             p.brightness, p.always_on, p.dim_s, p.beep_volume, p.bluetooth);
    return ESP_OK;
}

/* -------------------------------------------------------------- phrases */

/* Calls fn for each phrase of the stored blob; under the lock. The blob is
 * read into the PSRAM heap for as long as that takes (4 KB at most). */
static esp_err_t each_phrase_locked(config_phrase_fn fn, void *arg)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK; /* nothing stored yet: no phrases */
    }
    ESP_RETURN_ON_ERROR(err, TAG, "open phrases");
    size_t len = 0;
    err = nvs_get_blob(h, K_PHRASES, NULL, &len);
    char *buf = NULL;
    if (err == ESP_OK && len > 0) {
        buf = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
        err = buf != NULL ? nvs_get_blob(h, K_PHRASES, buf, &len) : ESP_ERR_NO_MEM;
    }
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err == ESP_OK && buf != NULL) {
        buf[len] = '\0';
        int k = 0;
        for (char *at = buf, *end; at != NULL && k < PHRASES_MAX; at = end != NULL ? end + 1 : NULL) {
            end = strchr(at, '\n');
            if (end != NULL) {
                *end = '\0';
            }
            /* An empty one (never stored, but not trusted either): left out,
             * and the list closes over it, for every reader. */
            if (at[0] != '\0') {
                fn(k++, at, arg);
            }
        }
    }
    free(buf);
    ESP_RETURN_ON_ERROR(err, TAG, "read phrases");
    return ESP_OK;
}

esp_err_t config_each_phrase(config_phrase_fn fn, void *arg, uint32_t *gen)
{
    lock();
    if (gen != NULL) {
        *gen = s_phrases_gen;
    }
    const esp_err_t err = each_phrase_locked(fn, arg);
    unlock();
    return err;
}

static void phrase_into_list(int k, const char *text, void *arg)
{
    (void)k;
    /* One that does not fit (stored by a firmware with more room) is left out. */
    (void)phrases_add(arg, text, strlen(text));
}

esp_err_t config_load_phrases(phrases_t *out, uint32_t *gen)
{
    out->count = 0, out->len = 0, out->blob[0] = '\0';
    const esp_err_t err = config_each_phrase(phrase_into_list, out, gen);
    if (err != ESP_OK) {
        out->count = 0, out->len = 0, out->blob[0] = '\0';
    }
    return err;
}

struct phrase_pick {
    int want;
    char *out;
    size_t cap;
    esp_err_t got;
};

static void phrase_pick(int k, const char *text, void *arg)
{
    struct phrase_pick *p = arg;
    if (k != p->want) {
        return;
    }
    /* Whole or not at all: a phrase cut short would be typed and sent so. */
    const size_t len = strlen(text);
    if (len < p->cap) {
        memcpy(p->out, text, len + 1);
        p->got = ESP_OK;
    } else {
        p->got = ESP_ERR_INVALID_SIZE;
    }
}

esp_err_t config_load_phrase(int k, uint32_t gen, char *out, size_t cap)
{
    if (cap == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    out[0] = '\0';
    struct phrase_pick p = {.want = k, .out = out, .cap = cap, .got = ESP_ERR_NOT_FOUND};
    lock();
    const esp_err_t err = gen != s_phrases_gen ? ESP_ERR_INVALID_STATE : each_phrase_locked(phrase_pick, &p);
    unlock();
    if (err != ESP_OK || p.got != ESP_OK) {
        out[0] = '\0';
    }
    return err != ESP_OK ? err : p.got;
}

esp_err_t config_save_phrases(const phrases_t *phrases)
{
    /* Stored as the list holds it: the phrases joined by '\n'. */
    if (phrases->len > PHRASES_BYTES_MAX || (phrases->count == 0) != (phrases->len == 0)) {
        return ESP_ERR_INVALID_SIZE;
    }
    lock();
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (phrases->len > 0) {
            err = nvs_set_blob(h, K_PHRASES, phrases->blob, phrases->len);
        } else {
            err = nvs_erase_key(h, K_PHRASES);
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            }
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    /* Even after an error: whether it landed is not known, so no list read
     * before this one names a phrase any more. */
    s_phrases_gen++;
    unlock();
    ESP_RETURN_ON_ERROR(err, TAG, "save phrases");
    ESP_LOGI(TAG, "%d phrase(s) saved, %u of %u bytes", phrases->count, (unsigned)phrases->len,
             (unsigned)PHRASES_BYTES_MAX);
    return ESP_OK;
}

/* ------------------------------------------------------------------ PIN */

esp_err_t config_load_lan_pin(char *out, size_t cap)
{
    out[0] = '\0';
    lock();
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        size_t len = cap;
        err = nvs_get_str(h, K_LAN_PIN, out, &len);
        nvs_close(h);
    }
    unlock();
    if (err != ESP_OK) {
        /* No namespace yet, or no PIN in it: nothing stored. */
        out[0] = '\0';
        return ESP_ERR_NOT_FOUND;
    }
    return ESP_OK;
}

esp_err_t config_save_lan_pin(const char *pin)
{
    lock();
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, K_LAN_PIN, pin);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    unlock();
    return err;
}

esp_err_t config_erase(void)
{
    lock();
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_all(h);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    /* Counted even if it failed part-way: what is stored is no longer what
     * anyone holds a copy of. */
    s_erase_count = s_erase_count + 1;
    s_phrases_gen++;
    unlock();
    ESP_RETURN_ON_ERROR(err, TAG, "erase");
    ESP_LOGW(TAG, "credentials erased");
    return ESP_OK;
}

uint32_t config_erase_count(void) { return s_erase_count; }

void config_mask_key(const char *key, char *out, size_t out_cap)
{
    if (out_cap == 0) {
        return;
    }
    const size_t n = key != NULL ? strlen(key) : 0;
    if (n == 0) {
        snprintf(out, out_cap, "<unset>");
    } else if (n <= 12) {
        /* Too short to reveal a prefix and a suffix without revealing most of
         * it. Something is probably wrong with the key anyway. */
        snprintf(out, out_cap, "<set, %u chars>", (unsigned)n);
    } else {
        snprintf(out, out_cap, "%.8s...%s", key, key + n - 4);
    }
}
