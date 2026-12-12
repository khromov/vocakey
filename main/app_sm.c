#include "app_sm.h"

#include <stdlib.h>
#include <string.h>

#include "audio_capture.h"
#include "beeper.h"
#include "ble_kbd.h"
#include "diagnostics.h"
#include "hid_kbd.h"
#include "core/hid_codes.h"
#include "core/quietgrid.h"
#include "core/undo.h"
#include "stt_client.h"
#include "config_store.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "net_wifi.h"
#include "orient.h"
#include "pmic.h"
#include "provisioning.h"
#include "sleep_gate.h"
#include "ui.h"

static const char *TAG = "sm";

#define EVENT_QUEUE_DEPTH 16
#define TICK_MS 500
/* While it is quiet (sleep_gate.h) the tick comes on the quiet's grid, at
 * every other of its points: it then wakes the chip together with the look
 * at the power chip, never by itself, and the cable's power is read every
 * 0.4 s, sooner than the 0.5 s of the rest of the time, never later. */
#define QUIET_TICK_MS (2 * QUIET_GRID_MS)
_Static_assert(QUIET_TICK_MS <= TICK_MS, "the cable is looked at no later while quiet than otherwise");
/* What this task times goes by the clock (esp_timer, which a sleeping chip
 * keeps exactly), not by counting ticks: the two kinds of tick are not the
 * same length, a tick count runs 2 % fast in the sleep, and ticks counted
 * only when the queue stayed empty for one let a run of events put the
 * error screen's end, or the next attempt to rejoin, off for as long as it
 * lasted. Each is looked at on every pass of the loop, at the tick's
 * fineness: up to one tick late, as it always was. */
#define ERROR_AUTO_CLEAR_MS 4000
/* Idle without Wi-Fi, the next attempt to rejoin comes this long after the
 * last, doubling each time up to the cap: a router that restarts is back in
 * seconds, and a network that has gone costs a scan a minute. */
#define RECONNECT_FIRST_MS 2000
#define RECONNECT_MAX_MS 60000

static QueueHandle_t s_queue;
static app_state_t s_state = ST_BOOT; /* written only by the sm task */
static app_config_t s_cfg;

/* Latched from the events themselves, so a guard reflects exactly what the
 * state machine has been told rather than whatever a driver happens to report
 * at the moment it is asked. Written only by the sm task. */
static bool s_wifi_up, s_usb;

/* The dictations typed since the last Send, newest on top, and the link they
 * were all typed over (hid_kbd_link()). Each Undo takes one back; Send takes
 * them all. Anything the device can tell leaves the screen not matching it --
 * typing, a Send or an Undo cut short, or typing now going over another link --
 * forgets them all. What it cannot see, it cannot account for: the cursor
 * moved or another window focused on the computer, or text typed or sent from
 * its own keyboard, and an Undo then backspaces from wherever the cursor now
 * is. Non-empty is what lights the Send and Undo buttons. Written only by the
 * sm task. */
static undo_stack_t s_undo;
static hid_link_t s_undo_link = HID_LINK_NONE;

/* PWR taps that came while an Undo was still backspacing: each is one more
 * Undo, run the moment the one before it finishes, so that three quick taps
 * take three dictations back. Never more than the stack still holds. Written
 * only by the sm task. */
static int s_undo_queued;
static bool s_undoing; /* ST_SENDING is running an Undo, not a Send or a phrase */

/* The phrase the next EV_PHRASE types: which one the screen asked for, and
 * from which list (app_sm_phrase(), from any task, under s_phrase_mux; -1 once
 * taken), and its text, read from the store by this task as it takes the
 * event. One phrase may be all of PHRASES_BYTES_MAX, so the text has its room
 * from the PSRAM heap, for that one turn of the loop (phrase_drop()). */
static portMUX_TYPE s_phrase_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_phrase_index = -1;
static uint32_t s_phrase_gen;
static char *s_phrase;

static void phrase_drop(void)
{
    free(s_phrase);
    s_phrase = NULL;
}

static void forget_all(void)
{
    undo_clear(&s_undo);
    s_undo_queued = 0;
}

/* A LAN settings save that arrived mid-dictation, held until the machine is
 * quiet. NET_CHANGED subsumes SETTINGS_CHANGED: rejoining reloads everything. */
static app_event_t s_deferred = EV_NONE;

/* What a refused press said was missing (ACT_HINT_NOT_READY), for as long as
 * that line is on the screen; NULL otherwise. An error reports something that
 * happened, and stays until the next recording. This line names a condition,
 * so it goes when the condition does: left up, the screen reads "Ready" over
 * "No computer connected". */
static const char *s_hint;

/* Every error line this task shows, and every clearing of it, goes through
 * these two, so that s_hint never outlives its own line. */
static void show_error(const char *text)
{
    s_hint = NULL;
    ui_set_error(text);
}

static void clear_msg(void)
{
    s_hint = NULL;
    ui_clear_msg();
}

/* What a press would be refused for right now, or NULL when nothing is
 * missing. */
static const char *not_ready_reason(void)
{
    return !s_usb      ? "No computer connected"
         : !s_wifi_up  ? "Wi-Fi not connected"
                       : cfgread_upload_refusal(s_cfg.unreadable);
}

/* Bluetooth is switched on and a computer is paired: typing has somewhere to
 * go as soon as that computer is in range. */
static bool bluetooth_has_a_computer(void)
{
#if CONFIG_VOCAKEY_ENABLE_BLE
    return ble_kbd_enabled() && ble_kbd_bonded();
#else
    return false;
#endif
}

/* What a stored setting changes outside s_cfg itself. */
static void apply_config(void)
{
    hid_kbd_set_layout(config_kbd_layout(&s_cfg));
    orient_set_mode(s_cfg.orientation);
    sleep_gate_saver(s_cfg.battery_saver); /* Battery saver: whether the chip may sleep in the dark at all */
    /* The screens keep a copy of some of these (the layout, the Send key,
     * the rotation, the two switches) and read it when a Settings screen
     * opens. One left open through this save would show the old ones, and
     * a tap on its switch would start from them. */
    ui_settings_changed();
    /* A save from an imported settings file brings the preferences set on
     * the device itself too: the screens own them, and take them here, with
     * the rest of the save, never halfway through a dictation. */
    ui_prefs_t prefs;
    uint32_t erase_count = 0;
    if (provisioning_take_prefs(&prefs, &erase_count)) {
        ui_set_prefs(&prefs, erase_count);
    }
}

/* Which of two parked events wins: entering setup (an erase) over a rejoin
 * over a plain reload, each of which does everything the next one does. */
static int deferred_rank(app_event_t ev)
{
    return ev == EV_ENTER_SETUP ? 3 : ev == EV_NET_CHANGED ? 2 : ev == EV_SETTINGS_CHANGED ? 1 : 0;
}

/* Send and Undo act on what was typed over one link to one computer. Once
 * typing would go anywhere else -- another host, the same one connected
 * again, or nowhere -- they have nothing to act on: Undo would backspace over
 * text it did not type. Checked on every event as well as on the idle tick,
 * so that a Send or Undo is never judged against a link that has gone. */
static void forget_if_link_changed(void)
{
    if (undo_depth(&s_undo) > 0 && hid_kbd_link() != s_undo_link) {
        ESP_LOGI(TAG, "the host changed; %d dictation(s) can no longer be sent or undone",
                 undo_depth(&s_undo));
        forget_all();
        ui_set_pending(false);
    }
}

void app_sm_phrase(int index, uint32_t gen)
{
    if (index < 0) {
        return;
    }
    taskENTER_CRITICAL(&s_phrase_mux);
    s_phrase_index = index;
    s_phrase_gen   = gen;
    taskEXIT_CRITICAL(&s_phrase_mux);
    app_sm_post(EV_PHRASE);
}

/* Takes the phrase asked for: -1 if it was taken already (an EV_PHRASE for a
 * request a later one replaced). */
static int take_phrase(uint32_t *gen)
{
    taskENTER_CRITICAL(&s_phrase_mux);
    const int k = s_phrase_index;
    *gen = s_phrase_gen;
    s_phrase_index = -1;
    taskEXIT_CRITICAL(&s_phrase_mux);
    return k;
}

app_state_t app_sm_state(void) { return s_state; }
bool app_sm_has_pending(void) { return undo_depth(&s_undo) > 0; }

bool app_sm_can_undo(void)
{
    const app_state_t st = s_state;
    const int left = undo_depth(&s_undo);
    return st == ST_IDLE_READY ? left > 0
         : st == ST_SENDING    ? s_undoing && s_undo_queued < left
                               : false;
}

void app_sm_post(app_event_t event)
{
    if (s_queue == NULL) {
        return;
    }
    /* Never block: the caller may be the UI task, a Wi-Fi event handler, or
     * an HTTP worker, none of which may stall. A dropped event is
     * recoverable; a stalled UI task is not. */
    if (xQueueSend(s_queue, &event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "event queue full, dropped event %d", (int)event);
    }
}

static sm_guards_t current_guards(void)
{
    sm_guards_t g = {
        .provisioned = config_is_provisioned(&s_cfg),
        .wifi_up     = s_wifi_up,
        /* A host that has enumerated us, not merely a cable delivering power. */
        .usb_mounted  = s_usb,
        .clip_usable  = audio_clip_usable(),
        .has_pending  = undo_depth(&s_undo) > 0,
        /* An endpoint or key stored by other firmware and too long to read
         * here: never the default in its place (core/cfgread.h). */
        .upload_refused = cfgread_upload_refusal(s_cfg.unreadable) != NULL,
        .wifi_retries = net_wifi_retries(),
    };
    return g;
}

/* The configured Send button maps to a single chord: Enter, optionally held
 * under a modifier the way chat apps bind "send". */
static void send_key_chord(send_key_t sk, uint8_t *mod, uint8_t *key)
{
    *key = HID_KEY_ENTER;
    switch (sk) {
    case SEND_KEY_CMD_ENTER:   *mod = HID_MOD_LGUI;   break;
    case SEND_KEY_CTRL_ENTER:  *mod = HID_MOD_LCTRL;  break;
    case SEND_KEY_SHIFT_ENTER: *mod = HID_MOD_LSHIFT; break;
    case SEND_KEY_ENTER:
    default:                   *mod = HID_MOD_NONE;   break;
    }
}

/* Everything between the release and the request: start the upload, level
 * the clip while it connects, then let it send the clip. A dictation's
 * ACT_UPLOAD_START runs it, and so does the bring-up build's `stt bench`
 * (perf_bench.c), which is how the bench times exactly what a dictation
 * runs; for the bench nothing reaches the screen. Inlined: the shipping
 * build's code stays what it was before the bench. */
static inline __attribute__((always_inline)) esp_err_t upload_clip(bool dictation)
{
    size_t total = 0;
    const uint8_t *wav = audio_clip_wav(&total); /* levelling changes neither length nor header */
    if (dictation) {
        ui_set_status("Transcribing...");
    }
#if PERF_HARNESS
    const esp_err_t err = dictation ? stt_start(&s_cfg, wav, total) : stt_bench_start(&s_cfg, wav, total);
#else
    const esp_err_t err = stt_start(&s_cfg, wav, total);
#endif
    if (err == ESP_OK) {
        /* On this task, core 1, while the request does DNS, TCP and TLS on
         * core 0: it reads the clip only after stt_body_ready(). Only what is
         * uploaded is worth levelling. A request that fails meanwhile posts
         * its EV_STT_FAIL, which this task takes once this is done. */
        audio_clip_level();
        stt_body_ready();
    }
    return err;
}

#if PERF_HARNESS
esp_err_t app_sm_bench_upload(void)
{
    /* Read from the bench's task: the same s_cfg a dictation uploads with. */
    return upload_clip(false);
}
#endif

static void run_actions(uint32_t actions)
{
    if (actions & ACT_PMIC_INIT) {
        pmic_status_t st;
        const esp_err_t err = pmic_init(&st);
        if (err == ESP_OK) {
            if (!st.aldo1_on) {
                ESP_LOGE(TAG, "ALDO1 still off after enable; the microphone will be silent");
            }
            app_sm_post(EV_PMIC_OK);
        } else {
            show_error("PMIC not found");
            app_sm_post(EV_PMIC_FAIL);
        }
    }
    if (actions & ACT_PROV_START) {
        /* Setup is also where an erase from the settings page lands: read
         * what is stored now, so that an erased device does not offer a way
         * Back to a network it no longer knows. And Battery saver went with
         * the rest: the chip stays awake from here, not from the next save. */
        (void)config_load(&s_cfg);
        sleep_gate_saver(s_cfg.battery_saver);
        prov_info_t info;
        if (provisioning_start(&info) == ESP_OK) {
            /* Paint the setup screen BEFORE the network scan, so entering setup
             * is instant. The scan runs on its own task (seconds of it used to
             * block this one, and with it the Back button), still before any
             * phone has joined the AP. */
            ui_show_setup(&info, config_is_provisioned(&s_cfg));
            provisioning_scan();
        } else {
            show_error("Setup AP failed");
        }
    }
    if (actions & ACT_PROV_STOP) {
        /* Switch to the main screen first so leaving setup is instant, THEN tear
         * the portal down. The delay lets the "Saved" page reach the phone before
         * the AP drops; config_load adopts the just-saved credentials for the
         * ACT_WIFI_START below. No reboot: this board powers off on esp_restart()
         * rather than restarting, so the AP->STA switch happens in place. */
        ui_show_main();
        vTaskDelay(pdMS_TO_TICKS(400));
        provisioning_stop();
        (void)config_load(&s_cfg);
        apply_config(); /* the setup page sets the layout and the orientation too */
    }
    if (actions & ACT_CONFIG_RELOAD) {
        /* Saved from the LAN settings page. Everything that reads s_cfg reads it
         * fresh per use (the STT request, the Send chord), and the typing task
         * is idle -- the state machine only gets here when quiet. */
        (void)config_load(&s_cfg);
        apply_config();
        ESP_LOGI(TAG, "settings reloaded");
    }
    if (actions & ACT_WIFI_RESTART) {
        /* A new network: drop the old association cleanly, then join the new
         * one below. The latches go down with it; EV_WIFI_UP restores them. */
        net_wifi_sta_stop();
        s_wifi_up = false;
        if (net_wifi_sta_connect(&s_cfg) != ESP_OK) {
            app_sm_post(EV_WIFI_DOWN);
        }
    }
    if (actions & (ACT_WIFI_START | ACT_WIFI_RETRY)) {
        if (net_wifi_sta_connect(&s_cfg) != ESP_OK) {
            app_sm_post(EV_WIFI_DOWN);
        }
    }
    if (actions & ACT_REC_START) {
        /* A new recording clears whatever went wrong last time. */
        clear_msg();
        audio_record_begin();
    }
    if (actions & ACT_REC_STOP) {
        audio_record_end();
    }
    if (actions & ACT_UPLOAD_START) {
        if (upload_clip(true) != ESP_OK) {
            show_error(stt_error());
            app_sm_post(EV_STT_FAIL);
        }
    }
    if (actions & ACT_UPLOAD_ABORT) {
        stt_abort();
    }
    if (actions & ACT_TYPE_START) {
        ui_set_status("Typing...");
        if (hid_kbd_type(stt_transcript()) != ESP_OK) {
            app_sm_post(EV_TYPE_ABORT);
        }
    }
    if (actions & ACT_TYPE_ABORT) {
        hid_kbd_abort();
    }
    if (actions & ACT_SEND_KEY) {
        /* Enter submits everything typed so far: none of it is Undo's now. */
        forget_all();
        s_undoing = false;
        uint8_t mod, key;
        send_key_chord(s_cfg.send_key, &mod, &key);
        if (hid_kbd_send(mod, key) != ESP_OK) {
            app_sm_post(EV_TYPE_ABORT);
        }
    }
    if (actions & ACT_PHRASE) {
        /* The Send chord at its end submits everything typed so far, as Send
         * does: none of it is Undo's now. A new thing done also clears what
         * went wrong last time, as a new recording does. */
        forget_all();
        s_undoing = false;
        clear_msg();
        uint8_t mod, key;
        send_key_chord(s_cfg.send_key, &mod, &key);
        /* The typing task takes a copy: the room goes at the end of this turn. */
        if (s_phrase == NULL || hid_kbd_phrase(s_phrase, mod, key) != ESP_OK) {
            app_sm_post(EV_TYPE_ABORT);
        }
    }
    if (actions & ACT_UNDO) {
        /* The newest dictation, and only that one: the next Undo takes the
         * one before it. */
        const int chars = undo_pop(&s_undo);
        s_undoing = true;
        ESP_LOGI(TAG, "undo %d characters, %d more dictation(s) left to undo", chars,
                 undo_depth(&s_undo));
        if (hid_kbd_undo(chars) != ESP_OK) {
            app_sm_post(EV_TYPE_ABORT);
        }
    }
    if (actions & ACT_HINT_QUIET) {
        /* Before ACT_CLIP_DISCARD below wipes the reason. This is what turns
         * "button goes red, then nothing" into an explanation. */
        beeper_play(BEEP_ERROR);
        show_error(audio_clip_reject_reason());
    }
    if (actions & ACT_CLIP_DISCARD) {
        audio_clip_discard();
    }
    if (actions & ACT_HINT_NOT_READY) {
        beeper_play(BEEP_ERROR);
        const char *why = not_ready_reason();
        show_error(why != NULL ? why : "Not ready");
        s_hint = why; /* sm_task takes the line down when this stops being true */
        /* No computer to type into, and Bluetooth has none to offer either:
         * it is switched off, or nothing is paired (a new device, or one whose
         * computer was forgotten). The line above says what is wrong; the
         * Bluetooth screen is where it is put right, so open it. With a
         * computer paired but away there is nothing to do there, and the
         * line is all there is to say. */
        if (!s_usb && !bluetooth_has_a_computer()) {
            ui_show_bluetooth();
        }
    }
    if (actions & ACT_SHOW_ERROR) {
        beeper_play(BEEP_ERROR);
        /* Prefer the real reason over a generic one. */
        /* "Settings": Wi-Fi, with its setup hotspot, is the first thing there. */
        show_error(!config_is_provisioned(&s_cfg) ? "Not set up - open Settings"
                 : stt_error()[0] != '\0'      ? stt_error()
                                               : "Error - wait, or open Settings");
        /* Once: until the next upload fails, an error is not the upload's. */
        stt_clear_error();
    }
}

static void sm_task(void *arg)
{
    (void)arg;

    /* Kick the machine out of ST_BOOT. */
    app_sm_post(EV_NONE);

    /* When the error screen clears itself, and when the next attempt to
     * rejoin is due: esp_timer's time, 0 while neither is running. */
    int64_t error_at_us = 0, reconnect_at_us = 0;
    int reconnect_wait = RECONNECT_FIRST_MS;

    for (;;) {
        app_event_t ev;
        diag_beat_sm();
        /* The two waits, started here once what they wait for holds, and
         * dropped when it no longer does. Nothing rejoins a network lost
         * while idle: the driver does not reconnect by itself, and
         * connecting's retries are over. */
        const bool wifi_lost = !s_wifi_up && config_is_provisioned(&s_cfg) &&
                               (s_state == ST_IDLE_READY || s_state == ST_NOT_READY);
        const int64_t top_us = esp_timer_get_time();
        if (s_state != ST_ERROR) {
            error_at_us = 0;
        } else if (error_at_us == 0) {
            error_at_us = top_us + ERROR_AUTO_CLEAR_MS * 1000LL;
        }
        if (!wifi_lost) {
            reconnect_at_us = 0;
        } else if (reconnect_at_us == 0) {
            reconnect_at_us = top_us + reconnect_wait * 1000LL;
        }

        const TickType_t tick = sleep_gate_is_quiet()
                                    ? quietgrid_wait(xTaskGetTickCount(), pdMS_TO_TICKS(QUIET_TICK_MS))
                                    : pdMS_TO_TICKS(TICK_MS);
        const bool idle = xQueueReceive(s_queue, &ev, tick) != pdTRUE;
        if (idle) {
            /* Idle tick.
             *
             * The record GUARD tracks tud_mounted(): an enumerated host is what
             * makes typing possible. The ICON tracks the PMIC's VBUS-good bit,
             * because tud_mounted() is configured bus-powered and never reports
             * a cable unplug on a board that keeps running on battery -- so the
             * icon would otherwise stay lit forever. Two signals, two meanings. */
            const bool vbus = pmic_vbus_present();
            hid_kbd_set_usb_power(vbus); /* before asking who is there: it is part of the answer */
            /* With a computer on the cable the chip does not sleep, and for
             * a few seconds after the cable gets power or a computer shows
             * on the bus, while one may still enumerate the keyboard: this
             * is what tells the gate of the cable, and what lets it see
             * those waits run out. */
            sleep_gate_usb(vbus, hid_kbd_usb_host());
            ui_set_usb(vbus);
            ui_set_ble((int)ble_kbd_status());
            const bool usb_now = hid_kbd_mounted();
            if (usb_now != s_usb) {
                app_sm_post(usb_now ? EV_USB_MOUNT : EV_USB_UNMOUNT);
            }
            forget_if_link_changed();
        }

        /* An error state clears itself so the device does not strand the
         * user on a dead screen — unless it is unprovisioned, in which case
         * sm_step() keeps it there on purpose. And the next attempt to
         * rejoin. Whether this pass's wait ran out or brought an event. */
        const int64_t now_us = esp_timer_get_time();
        enum { DUE_NONE, DUE_ERROR, DUE_REFUSED, DUE_RECONNECT } due = DUE_NONE;
        if (error_at_us != 0 && now_us >= error_at_us) {
            due = DUE_ERROR;
        } else if (idle && wifi_lost && net_wifi_refused()) {
            /* The AP refused the last attempt because it still held an
             * old association, which it has just dropped: ask again now
             * rather than after the ladder's wait (once; net_wifi.c). */
            due = DUE_REFUSED;
        } else if (reconnect_at_us != 0 && now_us >= reconnect_at_us) {
            due = DUE_RECONNECT;
        }
        /* What is due goes first. An event this pass brought goes back to
         * the front of the queue and is taken at the next, as if it had come
         * a moment later. With no room to put it back it is handled now, and
         * what is due is found due again at the next pass. */
        if (due != DUE_NONE && !idle && xQueueSendToFront(s_queue, &ev, 0) != pdTRUE) {
            due = DUE_NONE;
        }
        if (due == DUE_ERROR) {
            error_at_us = 0;
            ev          = EV_TIMEOUT;
        } else if (due != DUE_NONE) {
            reconnect_at_us = 0;
            if (due == DUE_RECONNECT) {
                reconnect_wait = reconnect_wait * 2 < RECONNECT_MAX_MS ? reconnect_wait * 2 : RECONNECT_MAX_MS;
            }
            ev = EV_RETRY;
        } else if (idle) {
            continue;
        }

        /* A save or an erase from the settings page never lands mid-dictation:
         * park it until we are quiet. (Entering setup is only parked during a
         * dictation, where it would otherwise be ignored and an erased device
         * would carry on with the credentials it still holds in RAM.) */
        const bool dictating = s_state == ST_RECORDING || s_state == ST_UPLOADING ||
                               s_state == ST_TYPING || s_state == ST_SENDING;
        if (((ev == EV_SETTINGS_CHANGED || ev == EV_NET_CHANGED) && !sm_is_quiet(s_state)) ||
            (ev == EV_ENTER_SETUP && dictating)) {
            if (deferred_rank(ev) > deferred_rank(s_deferred)) {
                s_deferred = ev;
            }
            ESP_LOGI(TAG, "holding %s until the current dictation finishes", sm_event_name(ev));
            continue;
        }

        /* Latch the preconditions before consulting the guards. */
        if (ev == EV_WIFI_UP) {
            s_wifi_up = true;
            reconnect_wait = RECONNECT_FIRST_MS; /* the next loss starts from soon again */
            /* The settings page on the LAN. Idempotent; and setup's own server
             * replaces it while the hotspot is up. */
            provisioning_lan_start();
        } else if (ev == EV_WIFI_DOWN) {
            s_wifi_up = false;
        }
        if (ev == EV_USB_MOUNT) s_usb = true;
        if (ev == EV_USB_UNMOUNT) s_usb = false;

        forget_if_link_changed(); /* before the guards: has_pending is about the link of now */

        /* A phrase is read from the store before the machine is asked. The
         * screen named it by its place in the list it showed; if the list has
         * been saved again since, that place may hold another phrase, which
         * would be typed and sent: so nothing goes, and only a word on the
         * screen changes. Nor does a phrase that the layout cannot type
         * whole: with the Send key after it, what was left out would be
         * missing from what is sent, or nothing but the Send key would be. A
         * request taken already, or one the machine is too busy for, is
         * dropped (the screen offers phrases only when quiet). */
        if (ev == EV_PHRASE) {
            uint32_t gen;
            const int k = take_phrase(&gen);
            if (k < 0 || !sm_is_quiet(s_state)) {
                continue;
            }
            s_phrase = heap_caps_malloc(PHRASES_BYTES_MAX + 1, MALLOC_CAP_SPIRAM);
            const esp_err_t got = s_phrase == NULL ? ESP_ERR_NO_MEM
                                : config_load_phrase(k, gen, s_phrase, PHRASES_BYTES_MAX + 1);
            const char *why = got == ESP_ERR_INVALID_STATE ? "Phrases changed, pick again"
                            : got == ESP_ERR_NO_MEM         ? "Out of memory"
                            : got != ESP_OK                 ? "Phrase not found"
                            : !hid_kbd_can_type(s_phrase)   ? "This layout can't type that phrase"
                                                            : NULL;
            if (why != NULL) {
                ESP_LOGW(TAG, "phrase %d not typed: %s", k + 1, why);
                phrase_drop();
                beeper_play(BEEP_ERROR);
                show_error(why);
                continue;
            }
        }

        /* Another Undo while one is still backspacing: queue it rather than
         * drop it, and run it when this one is done (below). */
        if (ev == EV_UNDO && s_state == ST_SENDING) {
            if (s_undoing && s_undo_queued < undo_depth(&s_undo)) {
                s_undo_queued++;
                ESP_LOGI(TAG, "undo queued behind the one running (%d waiting)", s_undo_queued);
            }
            continue;
        }

        const sm_guards_t g = current_guards();
        const sm_out_t out  = sm_step(s_state, ev, &g);

        if (out.next != s_state || out.actions != ACT_NONE) {
            ESP_LOGI(TAG, "%s --%s--> %s (actions 0x%04x) [wifi=%d usb=%d clip=%d]",
                     sm_state_name(s_state), sm_event_name(ev), sm_state_name(out.next),
                     (unsigned)out.actions, g.wifi_up, g.usb_mounted, g.clip_usable);
        }

        const app_state_t prev = s_state;
        s_state = out.next;

        /* A dictation becomes Undo's the moment it finishes typing, on top of
         * the ones before it: a new recording no longer pushes them out, so
         * several phrases can be dictated, then undone one by one. Typing or
         * keying cut short leaves an unknown amount on screen, so from there
         * no count can be trusted. (Send and Undo themselves are taken off in
         * run_actions, as they are issued.) */
        const bool keying = prev == ST_TYPING || prev == ST_SENDING;
        if (ev == EV_TYPE_DONE && prev == ST_TYPING) {
            hid_link_t where;
            const int chars = hid_kbd_last_typed(&where);
            if (chars > 0 && where != s_undo_link) {
                undo_clear(&s_undo); /* typed over a new link: the old ones are not there */
                s_undo_link = where;
            }
            undo_push(&s_undo, chars);
            /* And if the link went while this one was typing, this one is not
             * where typing goes now either. */
            forget_if_link_changed();
        } else if (keying && out.next != prev && ev != EV_TYPE_DONE) {
            if (undo_depth(&s_undo) > 0) {
                ESP_LOGI(TAG, "keying cut short; %d dictation(s) can no longer be undone",
                         undo_depth(&s_undo));
            }
            forget_all();
        }
        /* An Undo done: run the next one if PWR was tapped again meanwhile. */
        if (prev == ST_SENDING && out.next != ST_SENDING) {
            s_undoing = false;
            if (ev == EV_TYPE_DONE && s_undo_queued > 0 && undo_depth(&s_undo) > 0) {
                s_undo_queued--;
                app_sm_post(EV_UNDO);
            } else {
                s_undo_queued = 0;
            }
        }

        ui_set_state(s_state);

        /* Outcomes the action mask cannot express: a finished burst should
         * clear "Typing…", and a silent clip deserves to say so rather than
         * look like nothing happened. */
        if (ev == EV_TYPE_DONE) {
            clear_msg();
        } else if (ev == EV_STT_EMPTY) {
            ui_set_status("No speech detected");
        }

        run_actions(out.actions);
        phrase_drop(); /* typed (the typing task has its copy), or not taken */
        ui_set_pending(undo_depth(&s_undo) > 0); /* after run_actions: Send and Undo take from it */

        /* A hint is true only while the thing it names is missing. The moment
         * that changes -- the computer or the network is back, or something
         * else is now what is missing -- the line is out of date: take it
         * down, and the screen's own second line says what holds now. */
        if (s_hint != NULL) {
            const char *why = not_ready_reason();
            if (why == NULL || strcmp(why, s_hint) != 0) {
                clear_msg();
            }
        }

        if (s_deferred != EV_NONE && sm_is_quiet(s_state)) {
            app_sm_post(s_deferred);
            s_deferred = EV_NONE;
        }
    }
}

void app_sm_start(const app_config_t *cfg)
{
    s_cfg = *cfg;
    /* What of the stored settings the rest does not read from s_cfg itself
     * and has not been given by app_main: whether the chip may sleep. */
    sleep_gate_saver(s_cfg.battery_saver);

    s_queue = xQueueCreate(EVENT_QUEUE_DEPTH, sizeof(app_event_t));
    configASSERT(s_queue != NULL);
    /* Core 1, alongside audio; core 0 belongs to the radio. */
    xTaskCreatePinnedToCore(sm_task, "app_sm", 5120, NULL, 5, NULL, 1);
}
