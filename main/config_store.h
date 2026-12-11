/* Persistent configuration in NVS.
 *
 * Thread-safe: every function that touches NVS takes one lock, so a load
 * never sees half of a save. The settings page (HTTP server task), the state
 * machine and the UI task all call in. A config_load() followed by a
 * config_save() is two holds of that lock, not one: whoever changes a single
 * field of what is stored uses config_update(), which is one.
 *
 * SECURITY: the transcription API keys (one per profile) are stored in PLAINTEXT. Flash encryption is not
 * enabled (it burns eFuses irreversibly and breaks plaintext reflashing, which
 * the web-flasher story depends on). Anyone with physical access to the board
 * and a USB cable can recover the key with `esptool read_flash`. This is a
 * deliberate, documented trade-off for a personal device — see docs/security.md.
 * Erase the key with config_erase() before lending or selling the board. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/cfgread.h"
#include "core/phrases.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 32 bytes is the 802.11 SSID limit; 64 is the WPA2 passphrase limit.
 * Provider keys and endpoint URLs can both be substantially longer. */
#define CONFIG_SSID_CAP        33
#define CONFIG_PASS_CAP        65
#define CONFIG_API_KEY_CAP     256
#define CONFIG_STT_URL_CAP     256
#define CONFIG_STT_MODEL_CAP   64
#define CONFIG_STT_LANGUAGE_CAP 16
#define CONFIG_KBD_LAYOUT_CAP  16

/* Transcription profiles: up to this many services, each a whole Transcription
 * section (stt_profile_t), one of them in use. Numbered 1..4 on the screens,
 * 0..3 here. Profile 0 always exists; any other exists while it has an
 * endpoint. A name is optional, at most 24 bytes of UTF-8. */
#define CONFIG_PROFILES        4
#define CONFIG_PROFILE_NAME_CAP 25

/* The settings page (frontend/) reads these, and each field's limit above, from this file when it
 * is built (before every firmware build): the endpoint and model fields start with them, and their
 * reset buttons put them back. */
#define CONFIG_DEFAULT_STT_URL   "https://api.openai.com/v1/audio/transcriptions"
#define CONFIG_DEFAULT_STT_MODEL "gpt-transcribe"

/* What the Send button strikes. Enter is the safe default; the modified forms
 * are what chat apps (Slack, Discord, iMessage on macOS) bind to "send" so a
 * bare Enter inserts a newline instead. Chosen on the setup portal and stored
 * as a small integer, so adding a form must only ever append here. */
typedef enum {
    SEND_KEY_ENTER = 0,
    SEND_KEY_CMD_ENTER,   /* GUI (Cmd/Win) + Enter */
    SEND_KEY_CTRL_ENTER,  /* Ctrl + Enter */
    SEND_KEY_SHIFT_ENTER, /* Shift + Enter */
    SEND_KEY_COUNT,
} send_key_t;

/* Which way up the screen is. Stored as a small integer, so the values never
 * change and new ones only ever append. 0 is the default, which is also what a
 * device with no stored value (or a blank NVS) reads back.
 *
 * 2 and 3 are landscape values that older firmware may have stored. There is
 * no landscape mode, so they are placeholders: config_load() (and
 * config_orient_from_int()) turn them into ORIENT_UPRIGHT and ORIENT_FLIPPED,
 * and the next save writes that back. Nothing else ever sees them. */
typedef enum {
    ORIENT_UPRIGHT = 0,          /* the panel's native portrait frame */
    ORIENT_FLIPPED = 1,          /* the same, turned 180 degrees */
    ORIENT_LEGACY_LANDSCAPE = 2, /* reads back as ORIENT_UPRIGHT */
    ORIENT_LEGACY_LANDSCAPE_FLIPPED = 3, /* reads back as ORIENT_FLIPPED */
    ORIENT_AUTO = 4,             /* the accelerometer picks upright or flipped */
    ORIENT_COUNT,
} orient_t;

/* Any stored or submitted integer as one of ORIENT_UPRIGHT, ORIENT_FLIPPED or
 * ORIENT_AUTO: the legacy values as above, anything out of range as
 * ORIENT_UPRIGHT. */
orient_t config_orient_from_int(int value);

/* A transcription profile (core/sttprof.h): a whole Transcription section. */
typedef struct {
    char name[CONFIG_PROFILE_NAME_CAP]; /* optional: the screens fall back on the endpoint's host */
    char url[CONFIG_STT_URL_CAP];       /* profile 0: empty is the default (config_stt_url); others: empty is none */
    char model[CONFIG_STT_MODEL_CAP];
    char language[CONFIG_STT_LANGUAGE_CAP];
    char key[CONFIG_API_KEY_CAP];
    /* "Accept any certificate": an https:// endpoint is used without checking
     * its certificate at all, for a server with a self-signed one. Off by
     * default, and off in a record that predates it. It is stored as a
     * fingerprint of the endpoint it was turned on for, and reads back on
     * only while the endpoint is still that one: a URL changed any other way
     * (firmware that does not know the switch, say) is checked again. */
    bool insecure;
    /* Its string fields stored but not readable here (CFGREAD_NAME, _URL,
     * _MODEL, _LANG, _KEY; core/cfgread.h), each left empty: the key too while
     * the endpoint is unreadable. Set by a load; never stored. */
    unsigned unreadable;
} stt_profile_t;

typedef struct {
    char wifi_ssid[CONFIG_SSID_CAP];
    char wifi_pass[CONFIG_PASS_CAP];
    /* The transcription profile in use (0..CONFIG_PROFILES-1), and the
     * profile itself. config_save() stores neither: config_save_profile()
     * stores a profile, config_use_profile() which one is in use. */
    int stt_profile;
    stt_profile_t stt;
    /* A keymap name from core/keymap.h — the layout the HOST is configured
     * with, not a preference of ours: the host interprets our scancodes
     * through whatever layout it has set. */
    char kbd_layout[CONFIG_KBD_LAYOUT_CAP];
    send_key_t send_key;
    orient_t orientation; /* never a legacy value after config_load() */
    /* "Update firmware without asking": a computer's request to restart into
     * the bootloader (core/updreq.h) is acted on at once, with no question on
     * the screen. Off by default, and off in a record that predates it: any
     * computer the keyboard is plugged into can then flash it. Set on the
     * device (Settings, Updates) or on the settings page. */
    bool update_unasked;
    /* "Battery saver": the chip may sleep while the screen is dark and no
     * computer is on the USB cable (ESP-IDF's automatic light sleep, with
     * Wi-Fi and Bluetooth still connected: sleep_gate.h). Off by default, and
     * off in a record that predates it: the firmware then runs as it did
     * before it could sleep. Set on the device (Settings, Battery saver) or
     * on the settings page. */
    bool battery_saver;
    /* The string fields stored but not readable here (CFGREAD_*, core/cfgread.h):
     * longer than their field, written by other firmware. Each is left empty, the
     * key too while the endpoint is unreadable, and nothing is uploaded while
     * either is (cfgread_upload_refusal). The profile's are here too (as in
     * stt.unreadable). A save leaves each stored as it is while it is still
     * empty. Set by config_load(); never stored. */
    unsigned unreadable;
} app_config_t;

/* Reads NVS into *cfg. Missing keys yield empty strings, not an error, and so
 * do values too long for their field (marked in cfg->unreadable).
 * On first boot, seeds NVS from main/secrets.h if that file exists. */
esp_err_t config_load(app_config_t *cfg);

/* Writes every field, but a field marked in cfg->unreadable that is still
 * empty: that one stays stored as it is (cfgread_save_keeps). Not the
 * transcription profile, nor which one is in use: see below. */
esp_err_t config_save(const app_config_t *cfg);

/* A load, an edit and a save under one hold of the lock: edit() is handed
 * what is stored and changes the fields it is about, and nothing else can be
 * saved in between -- so a field set on the device's screen cannot undo a save
 * the settings page made a moment earlier, or the other way round. edit() runs
 * with the lock held: it must only touch *cfg, and not the profile (which
 * config_save() does not store). Returns what the load or the save returned;
 * after a failed load nothing is saved. */
typedef void (*config_edit_fn)(app_config_t *cfg, void *arg);
/* erase_count is config_erase_count() as the caller last saw it: if the store
 * has been erased since, nothing is saved and ESP_ERR_INVALID_STATE comes
 * back, so that an edit made before an erase cannot write itself into the
 * erased store (config_save_ui_prefs does the same). */
esp_err_t config_update(config_edit_fn edit, void *arg, uint32_t erase_count);

/* True once an SSID is stored. The API key is allowed to be absent for local
 * transcription servers that do not use bearer authentication. */
bool config_is_provisioned(const app_config_t *cfg);

/* Older NVS records predate configurable backends. Empty URL/model fields map
 * to the OpenAI defaults so firmware upgrades preserve existing behaviour (only
 * profile 0 can be such a record: another with no endpoint does not exist). An
 * unreadable URL is empty too, but is no such record: check
 * cfgread_upload_refusal(cfg->unreadable) before sending anything to it. */
const char *config_stt_url(const stt_profile_t *p);
const char *config_stt_model(const stt_profile_t *p);

/* The transcription profiles (core/sttprof.h). config_load() reads the one in
 * use into cfg->stt; these read and write any of them, k in 0..CONFIG_PROFILES-1.
 *
 * config_load_profile(): profile k as stored. One that does not exist (k > 0
 * with no endpoint) reads back all empty, with *used false (used may be NULL).
 *
 * config_save_profile(): profile k, as config_save() writes a field: a value
 * marked in p->unreadable and still empty stays stored. For k > 0 an empty
 * endpoint deletes the profile instead; if it was the one in use, profile 0
 * is from then on. (Profile 0 with an empty endpoint is the default one.)
 *
 * config_use_profile(): puts profile k in use. ESP_ERR_NOT_FOUND: it does not
 * exist; ESP_ERR_INVALID_STATE: the store was erased since the caller read
 * erase_count (config_erase_count()), as config_update(). */
esp_err_t config_load_profile(int k, stt_profile_t *p, bool *used);
esp_err_t config_save_profile(int k, const stt_profile_t *p);
esp_err_t config_use_profile(int k, uint32_t erase_count);

/* Empty maps to "us" — records written before layouts were configurable keep
 * typing exactly as they did. */
const char *config_kbd_layout(const app_config_t *cfg);

/* Preferences set on the device itself, by the UI. Same namespace as the rest
 * (so "Erase stored credentials" resets them too), but loaded and saved on
 * their own, and saving one never rewrites the credentials. The settings page
 * reads them only for a settings file, and a save from an imported one hands
 * them to the UI through the state machine (ui_set_prefs), which stores them. */
#define UI_PREFS_BRIGHTNESS_MAX     8
#define UI_PREFS_DIM_NEVER          0 /* dim_s: the screen never dims */
#define UI_PREFS_DIM_MIN_S          15
#define UI_PREFS_DIM_MAX_S          300
#define UI_PREFS_DEFAULT_BRIGHTNESS 6
#define UI_PREFS_DEFAULT_ALWAYS_ON  1
#define UI_PREFS_DEFAULT_DIM_S      30
#define UI_PREFS_DEFAULT_BEEP_VOL   65
#define UI_PREFS_DEFAULT_BLUETOOTH  1

/* The dimming times the Display screen offers (ui_settings.h's DIM_S): the
 * only ones a settings file's save may set, so that the screen can name what
 * is stored. */
static inline bool ui_prefs_dim_offered(unsigned s)
{
    return s == UI_PREFS_DIM_NEVER || s == 15 || s == 30 || s == 60 || s == 300;
}

typedef struct {
    uint8_t  brightness;  /* 0..8, a step index; default 6 */
    uint8_t  always_on;   /* 0/1; default 1 */
    uint16_t dim_s;       /* seconds idle before the screen dims; 15..300, or 0 for never; default 30 */
    uint8_t  beep_volume; /* 0..100, 0 = silent; default 65 */
    uint8_t  bluetooth;   /* 0/1: the Bluetooth keyboard is switched on; default 1 */
} ui_prefs_t;

/* Missing keys (or no namespace yet) yield the defaults; stored values are
 * clamped into range. On an NVS error *out still holds the defaults. */
esp_err_t config_load_ui_prefs(ui_prefs_t *out);

/* Writes them all, clamped into range first -- unless the store has been
 * erased since the caller read `erase_count` (config_erase_count()). Then
 * they are preferences of the device as it was before the erase, nothing is
 * written, and the answer is ESP_ERR_INVALID_STATE. */
esp_err_t config_save_ui_prefs(const ui_prefs_t *prefs, uint32_t erase_count);

/* The phrases (core/phrases.h), written on the settings page. Kept apart from
 * app_config_t, whose copies (the state machine's, the settings page's, the
 * UI's) would otherwise each carry 4 KB of them, and in the same namespace, so
 * an erase takes them. Stored as one NVS value, so that a save replaces the
 * whole list or, failing, leaves the old one: never half of each.
 *
 * The list: in its stored order, with no empty ones. Nothing stored (or no
 * namespace yet) is no phrases.
 *
 * Its generation: a number that changes with every save of the phrases and
 * every erase, since power-on. A phrase is named by its place in the list (k,
 * from 0), and a place means a phrase only in the list it was read from: a
 * reader that names one later says which generation it read.
 *
 * config_each_phrase() hands them over one at a time, so that a reader that
 * wants only the start of each needs no room for all ten: fn gets each phrase
 * in turn, `text` valid only during the call, and runs with the store's lock
 * held, so it must not call into config_*. *gen (may be NULL): the list's
 * generation. */
typedef void (*config_phrase_fn)(int k, const char *text, void *arg);
esp_err_t config_each_phrase(config_phrase_fn fn, void *arg, uint32_t *gen);
esp_err_t config_load_phrases(phrases_t *out, uint32_t *gen);
/* Phrase k of the list of generation `gen` into out (PHRASES_BYTES_MAX + 1
 * bytes for any phrase to fit). ESP_ERR_INVALID_STATE: the list has changed
 * since; ESP_ERR_NOT_FOUND: it is shorter; ESP_ERR_INVALID_SIZE: the phrase
 * does not fit in out (nothing of it is copied). */
esp_err_t config_load_phrase(int k, uint32_t gen, char *out, size_t cap);
/* The whole list, replacing the stored one. ESP_ERR_INVALID_SIZE: it is over
 * PHRASES_BYTES_MAX (phrases_add() never makes such a list). */
esp_err_t config_save_phrases(const phrases_t *phrases);

/* The LAN settings page's PIN. Kept in the same namespace as everything else,
 * so erasing the credentials takes it too. Load returns ESP_ERR_NOT_FOUND
 * (and an empty string) when none has been drawn yet. */
esp_err_t config_load_lan_pin(char *out, size_t cap);
esp_err_t config_save_lan_pin(const char *pin);

/* Wipes the whole namespace. Used by the portal's "Erase credentials". */
esp_err_t config_erase(void);

/* How many times config_erase() has wiped the store since power-on. Whoever
 * keeps a copy of something stored (the UI: its preferences, the PIN it shows)
 * compares this with the count it last saw to learn that the copy is of a
 * device that no longer exists. */
uint32_t config_erase_count(void);

/* "sk-proj-…GH4a" — for logs and the on-screen status line. Never log the
 * key itself; ESP_LOG output goes over a serial console anyone can attach. */
void config_mask_key(const char *key, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif
