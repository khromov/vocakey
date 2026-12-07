#include "hw_button.h"

#include "app_sm.h"
#include "audio_capture.h"
#include "beeper.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net_wifi.h"
#include "psram_task.h"
#include "ui.h"

static const char *TAG = "button";

/* BOOT pulls GPIO0 low when pressed; the board has its own pull-up. */
#define BOOT_GPIO GPIO_NUM_0

/* Polled rather than interrupt-driven: a contact that bounces needs a debounce
 * timer either way. A new level must hold for a few polls in a row before it
 * counts. Few for a press, whose tone the user is waiting for (5-10 ms after
 * the contact closes); more for a release, where a contact that bounces open
 * for a moment must not end the dictation. */
#define POLL_MS         5
#define PRESS_SAMPLES   2
#define RELEASE_SAMPLES 4

/* PWR presses come from the display engine, which reads the AXP2101 every
 * 100 ms, so asking more often than this gains nothing. */
#define PWR_EVERY        6 /* polls of BOOT per look at PWR: 30 ms */

/* With a dictation typed and waiting, BOOT does two things: a tap sends it,
 * a hold dictates another phrase after it. A press is a tap if it is over
 * within this long. Either way the recording starts at the press, with its
 * tone, so a hold never waits; a tap drops it again and sends. */
#define TAP_MS           350

/* The contacts click as they part, before the debounce sees the release.
 * Measured in 6 clips: a 4-6 ms click at about -30 dBFS, 14-42 ms before the
 * release counted, which levelling then raised into an audible pop. Nothing
 * from this long before the release is kept. */
#define RELEASE_CLICK_US 60000

/* Send and Undo have something to act on: the same test as the screen's own
 * two buttons, so a hardware button never clicks for what the screen shows as
 * unavailable. */
static bool can_act(void)
{
    return app_sm_has_pending() && app_sm_state() == ST_IDLE_READY;
}

/* PWR undoes the newest dictation not yet sent; tapped again, the one before
 * it, even while the first is still being backspaced (the state machine queues
 * it). With nothing to undo the state machine would ignore it in silence,
 * which without looking at the screen reads as a dead button, so say so with
 * the error tone instead.
 *
 * Only a tap is ours. A press of a second or more is a long press, the start
 * of holding PWR down to power the board off: ui_pwr_event() itself shows the
 * countdown for that, and nothing is undone when it is let go. Half a second
 * before the chip switches the board off, the board leaves the Wi-Fi network,
 * and rejoins it if it is still on when the hold ends (ui.h). */
static void pwr_poll(void)
{
    const uint8_t ev = ui_pwr_event();
    if (ev & UI_PWR_LEAVE) {
        net_wifi_leave();
    }
    if (ev & UI_PWR_STAY) {
        net_wifi_stay();
    }
    if (ev & UI_PWR_MENU) { /* a menu is open: the tap was its, and is already handed over (ui.h) */
        ESP_LOGI(TAG, "PWR in a menu");
        ui_note_hw_button();
    }
    if (!(ev & UI_PWR_CLICK)) {
        return;
    }
    ui_full_speed(); /* first: see ui.h */
    if (!app_sm_can_undo()) {
        ESP_LOGI(TAG, "PWR Undo: nothing typed to undo");
        beeper_play(BEEP_ERROR);
    } else {
        ESP_LOGI(TAG, "PWR Undo");
        beeper_play(BEEP_PRESS);
        app_sm_post(EV_UNDO);
    }
    ui_note_hw_button(); /* last: see ui.h */
}

/* Same order as the touch handlers: the tone is bound to the button, not to
 * what the state machine makes of it, so a refused press still clicks (and
 * then gets the error tone). A press that may yet be a tap for Send posts the
 * quiet form: Send needs no Wi-Fi, so a tap must not say it is missing. */
static void talk_start(bool may_send)
{
    ESP_LOGD(TAG, "BOOT talk");
    beeper_play(BEEP_PRESS);
    app_sm_post(may_send ? EV_BTN_PRESS_QUIET : EV_BTN_PRESS);
}

static void talk_stop(void)
{
    ESP_LOGD(TAG, "BOOT released");
    audio_record_cut(esp_timer_get_time() - RELEASE_CLICK_US);
    beeper_play(BEEP_RELEASE);
    app_sm_post(EV_BTN_RELEASE);
}

static void button_task(void *arg)
{
    (void)arg;
    bool pressed = false;
    int agree = 0;
    int pwr_tick = 0;
    bool talking = false;  /* this press is holding a recording open */
    bool may_send = false; /* a tap on this press would be Send */
    bool held     = false; /* ...and it has been held past one */
    int64_t down_us = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        if (++pwr_tick >= PWR_EVERY) {
            pwr_tick = 0;
            pwr_poll();
        }
        /* Held past a tap: a dictation after all. If the quiet press could
         * not start one, the plain press now says why. */
        if (talking && may_send && !held && esp_timer_get_time() - down_us >= TAP_MS * 1000) {
            held = true;
            if (app_sm_state() != ST_RECORDING) {
                app_sm_post(EV_BTN_PRESS);
            }
        }
        const bool level_pressed = gpio_get_level(BOOT_GPIO) == 0;
        if (level_pressed == pressed) {
            agree = 0;
            continue;
        }
        if (++agree < (level_pressed ? PRESS_SAMPLES : RELEASE_SAMPLES)) {
            continue;
        }
        agree = 0;
        pressed = level_pressed;

        if (pressed && ui_menu_open()) {
            /* A menu is open: the press is its, not a dictation nor a Send
             * (ui.h), and its release is nobody's. On the press, as a
             * dictation would start: what it does shows at the next frame. */
            ESP_LOGI(TAG, "BOOT in a menu");
            ui_menu_press(true);
            ui_note_hw_button();
        } else if (pressed) {
            ui_full_speed(); /* first, before the tone: see ui.h */
            may_send = can_act();
            held     = false;
            down_us  = esp_timer_get_time();
            talking  = true;
            talk_start(may_send);
            /* Last: on a dimmed screen this runs the frame task ahead of
             * this one, and the tone and the recording come first (ui.h). */
            ui_note_hw_button();
        } else if (talking) {
            talking = false;
            if (may_send && esp_timer_get_time() - down_us < TAP_MS * 1000) {
                /* The press's own tone was the click; Send makes no other. */
                ESP_LOGI(TAG, "BOOT Send");
                app_sm_post(EV_REC_CANCEL);
                app_sm_post(EV_SEND);
            } else {
                talk_stop();
            }
        }
    }
}

esp_err_t hw_button_start(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOOT_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "gpio0");

    /* Core 1 with the state machine and audio. It only polls, but a PWR tap
     * logs and plays a tone from here, and 2560 bytes left that path about
     * 500 to spare. Its stack is in PSRAM (psram_task.h): never start a flash
     * operation (NVS...) from this task. */
    ESP_RETURN_ON_FALSE(
        task_create_psram_stack(button_task, "button", 3584, NULL, 4, NULL, 1) == pdPASS,
        ESP_FAIL, TAG, "task");
    ESP_LOGI(TAG, "BOOT: hold to talk, tap to Send what was typed; PWR: Undo; in a menu, top: its one control, bottom: back");
    return ESP_OK;
}
