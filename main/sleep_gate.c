#include "sleep_gate.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_capture.h"
#include "board.h"
#include "core/sleepgate.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hw_button.h"
#include "net_wifi.h"
#include "orient.h"
#include "ui.h"

static const char *TAG = "sleep";

#define BOOT_GPIO GPIO_NUM_0

/* Held whenever the chip may not sleep. ESP-IDF's drivers hold their own on
 * top while they run: I2S, the display's SPI bus, I2C during a transfer,
 * Wi-Fi and Bluetooth while their radio is on. */
static esp_pm_lock_handle_t s_lock;

/* What the gate has been told, and what it has done about it. Under s_mux,
 * which BOOT's interrupt handler takes too. */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool saver; /* "Battery saver" is on (sleep_gate_saver()); off, nothing below can make it quiet */
    bool dark, held;
    bool usb_power, usb_host;
    int64_t usb_since_us;    /* when the cable got power, or the start */
    int64_t usb_seen_us;     /* when a computer last showed on the bus (sleep_gate_usb_seen()); 0: never */
    bool reset_spent;        /* a reset of the bus was believed, and nothing has been said since (core/sleepgate.h) */
    int64_t ignore_until_us; /* a bring-up build's measuring window; 0: none */
    bool quiet;              /* the loops are slowed and the pins armed */
    bool locked;             /* s_lock is held */
} s = {.locked = true};

/* One task at a time through apply(): going quiet and coming out of it call
 * into the screens, the button task and the orientation task. */
static SemaphoreHandle_t s_apply;

/* Since the start; written by the idle task as a sleep ends (interrupts off),
 * read under s_mux. */
static uint32_t s_naps, s_refused, s_gpio_wakes;
static uint64_t s_asleep_us;

/* Under s_mux. */
static void inputs(sleepgate_in_t *in, int64_t now)
{
    const int64_t ms = (now - s.usb_since_us) / 1000;
    const int64_t bus_ms = s.usb_seen_us != 0 ? (now - s.usb_seen_us) / 1000 : UINT32_MAX;
    *in = (sleepgate_in_t){
        .saver        = s.saver,
        .dark         = s.dark,
        .held         = s.held,
        .usb_power    = s.usb_power,
        .usb_host     = s.usb_host,
        .usb_power_ms = ms > UINT32_MAX ? UINT32_MAX : (uint32_t)ms,
        .usb_bus_ms   = bus_ms > UINT32_MAX ? UINT32_MAX : bus_ms < 0 ? 0 : (uint32_t)bus_ms,
        .usb_ignored  = s.ignore_until_us != 0 && now < s.ignore_until_us,
    };
}

/* Under s_mux, from a task: the lock as the gate has it now. Never let go
 * before the loops are quiet and the pins armed: a sleep that BOOT could not
 * end would be a dead button. */
static void lock_sync(int64_t now)
{
    sleepgate_in_t in;
    inputs(&in, now);
    const bool sleep = s.quiet && sleepgate(&in) == SLEEPGATE_SLEEP;
    if (sleep == !s.locked) {
        return;
    }
    if (sleep) {
        esp_pm_lock_release(s_lock);
    } else {
        esp_pm_lock_acquire(s_lock);
    }
    s.locked = !sleep;
}

/* Quiet, or no longer: the loops that poll, the pins that wake, and the speaker's amplifier. */
static void quiet_set(bool quiet)
{
    net_wifi_ps_quiet(quiet); /* Wi-Fi listens to fewer beacons; only noted here, the UI worker applies it (net_wifi.h) */
    ui_quiet(quiet);            /* Halo's frames and its looks at the power chip, the touch pin, the UI worker */
    hw_button_quiet(quiet);     /* BOOT: by its interrupt instead of every 5 ms */
    orient_quiet(quiet);        /* Automatic rotation: the accelerometer once a second */
    audio_capture_quiet(quiet); /* the amplifier sleeps with the audio path (audio_capture.h) */
}

/* From a task: the quiet follows what the gate was told, and the lock
 * follows both. Out of the quiet the lock is taken first, into it it is let
 * go last. */
static void apply(void)
{
    if (s_apply == NULL) {
        return;
    }
    xSemaphoreTake(s_apply, portMAX_DELAY);
    for (;;) {
        sleepgate_in_t in;
        portENTER_CRITICAL(&s_mux);
        int64_t now = esp_timer_get_time();
        inputs(&in, now);
        const bool want = sleepgate_quiet(&in);
        const bool was  = s.quiet;
        if (!want) {
            s.quiet = false;
        }
        lock_sync(now);
        portEXIT_CRITICAL(&s_mux);
        if (want == was) {
            break;
        }
        quiet_set(want);
        if (want) {
            portENTER_CRITICAL(&s_mux);
            s.quiet = true;
            lock_sync(esp_timer_get_time());
            portEXIT_CRITICAL(&s_mux);
        }
        ESP_LOGI(TAG, "%s", want ? "quiet: the chip may sleep" : sleepgate_name(sleepgate(&in)));
        /* Again: what the gate was told may have changed meanwhile */
    }
    xSemaphoreGive(s_apply);
}

void sleep_gate_saver(bool on)
{
    portENTER_CRITICAL(&s_mux);
    const bool was = s.saver;
    s.saver        = on;
    portEXIT_CRITICAL(&s_mux);
    if (was == on) {
        return; /* at every reload of the settings: nothing new */
    }
    ESP_LOGI(TAG, "Battery saver %s",
             on ? "on: the chip may sleep while the screen is dark" : "off: the chip stays awake");
    apply();
}

void sleep_gate_dark(bool dark)
{
    if (s.dark == dark) {
        return; /* every frame: nothing new */
    }
    portENTER_CRITICAL(&s_mux);
    s.dark = dark;
    portEXIT_CRITICAL(&s_mux);
    apply();
}

/* A bring-up build's measuring window (`sleep window`, below) switches the
 * console's USB pad off for as long as it lasts, and this switches it on
 * again. Light sleep switches that pad off for every sleep by itself and on
 * after it, tens of times a second, and a computer that gets an answer from
 * a port only now and then ends up with a device it neither has nor lets go
 * of: after a window of minutes the port did not come back until the
 * computer was made to enumerate it again. Off for the whole window, the
 * port is silent and nothing else: the computer keeps it (macOS showed the
 * same device at the same address during a window of 25 minutes and after
 * it) and finds it answering again when the window is over and the chip is
 * awake. */
#if !CONFIG_VOCAKEY_ENABLE_HID
#include "hal/usb_serial_jtag_ll.h"
static void window_begin(void) { usb_serial_jtag_ll_phy_enable_pad(false); }
static void window_end(void)
{
    usb_serial_jtag_ll_phy_enable_pad(true);
    ESP_LOGI(TAG, "the window is over: the console's port answers again");
}
#else
static void window_end(void) {}
#endif

void sleep_gate_usb(bool power, bool host)
{
    bool window_over = false;
    portENTER_CRITICAL(&s_mux);
    const int64_t now = esp_timer_get_time();
    if (power && !s.usb_power) {
        s.usb_since_us = now;
        s.reset_spent  = false;
    }
    s.usb_power = power;
    s.usb_host  = host;
    if (s.ignore_until_us != 0 && now >= s.ignore_until_us) {
        s.ignore_until_us = 0;
        window_over       = true;
    }
    portEXIT_CRITICAL(&s_mux);
    apply();
    if (window_over) {
        window_end(); /* after apply(): awake again before the port answers */
    }
}

/* From TinyUSB's interrupt handler or its task (hid_kbd.c): the lock at
 * once, with no asking of the gate (as for a button, below). The quiet ends
 * at the state machine's next look, if the wait is still running then. */
void sleep_gate_usb_seen(bool talked)
{
    if (s_lock == NULL) {
        return;
    }
    portENTER_CRITICAL_SAFE(&s_mux);
    if (sleepgate_bus(talked ? SLEEPGATE_BUS_TALK : SLEEPGATE_BUS_RESET, &s.reset_spent)) {
        s.usb_seen_us = esp_timer_get_time();
        if (!s.locked) {
            esp_pm_lock_acquire(s_lock);
            s.locked = true;
        }
    }
    portEXIT_CRITICAL_SAFE(&s_mux);
}

/* BOOT's handler can run while the flash cache is off (the GPIO interrupt
 * service is Halo's, installed for that), so nothing here may be in flash:
 * not lock_sync(), which asks core/sleepgate.c. Holding needs no asking. */
void IRAM_ATTR sleep_gate_hold_from_isr(void)
{
    portENTER_CRITICAL_ISR(&s_mux);
    s.held = true;
    if (!s.locked) {
        esp_pm_lock_acquire(s_lock);
        s.locked = true;
    }
    portEXIT_CRITICAL_ISR(&s_mux);
}

void sleep_gate_hold(bool held)
{
    portENTER_CRITICAL(&s_mux);
    s.held = held;
    lock_sync(esp_timer_get_time());
    portEXIT_CRITICAL(&s_mux);
}

void sleep_gate_stats(uint32_t *naps, uint64_t *asleep_us)
{
    portENTER_CRITICAL(&s_mux);
    *naps      = s_naps;
    *asleep_us = s_asleep_us;
    portEXIT_CRITICAL(&s_mux);
}

/* ESP-IDF calls this on the idle task every time it has looked at sleeping,
 * interrupts still off, with how long the attempt took: nothing, if the next
 * timer was too near to try (the wake-up causes are then the last sleep's,
 * and mean nothing). An attempt the chip refused (something was already
 * asking for it; it can take over a millisecond all the same) has no causes
 * at all, which is how it is told from a sleep and kept out of the count.
 *
 * A pin that woke the chip is told to whoever reads it. BOOT's interrupt goes
 * by its level and the button is still down, so it needs no help. The touch
 * chip's pulse is about a millisecond long and can be over before interrupts
 * are back on: after a sleep a pin ended, and after a refused one, which a
 * pulse during the way into the sleep makes and which says nothing of why.
 * So in both cases, unless BOOT is what is down, the touch chip's report is
 * read. A refusal for another reason costs one read that finds no finger.
 *
 * In flash, and what it calls too: right while ESP-IDF's own sleep code is
 * (CONFIG_PM_SLP_IRAM_OPT off). It reads no static of a file that
 * main/linker.lf keeps in PSRAM. */
static esp_err_t on_wake(int64_t slept_us, void *arg)
{
    (void)arg;
    if (slept_us <= 0) {
        return ESP_OK;
    }
    const uint32_t causes = esp_sleep_get_wakeup_causes();
    const bool refused    = (causes & BIT(ESP_SLEEP_WAKEUP_UNDEFINED)) != 0;
    const bool pin        = (causes & BIT(ESP_SLEEP_WAKEUP_GPIO)) != 0;
    portENTER_CRITICAL_ISR(&s_mux);
    if (refused) {
        s_refused++;
    } else {
        s_naps++;
        s_asleep_us += (uint64_t)slept_us;
    }
    if (pin) {
        s_gpio_wakes++;
    }
    portEXIT_CRITICAL_ISR(&s_mux);
    if ((pin || refused) && gpio_get_level(BOOT_GPIO) != 0) {
        ui_touch_woke();
    }
    return ESP_OK;
}

esp_err_t sleep_gate_init(void)
{
    ESP_RETURN_ON_ERROR(esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "awake", &s_lock), TAG, "lock");
    ESP_RETURN_ON_ERROR(esp_pm_lock_acquire(s_lock), TAG, "lock");
    s.usb_since_us = esp_timer_get_time();

    /* What a sleep needs to be ended and counted, before anything can sleep.
     * The pins themselves are armed when it goes quiet (quiet_set()). */
    ESP_RETURN_ON_ERROR(esp_sleep_enable_gpio_wakeup(), TAG, "gpio wakeup");
    esp_pm_sleep_cbs_register_config_t cbs = {.exit_cb = on_wake};
    ESP_RETURN_ON_ERROR(esp_pm_light_sleep_register_cbs(&cbs), TAG, "sleep callback");

    /* One frequency for every mode: ESP-IDF then never switches the clock,
     * which stays Halo's (240 MHz lit, 80 dimmed or dark; the shim says why
     * that must not be two masters). What is left of power management is the
     * sleep. Its own line about it is at INFO; ours says the same. */
    esp_log_level_set("pm", ESP_LOG_WARN);
    const esp_pm_config_t pm = {
        .max_freq_mhz       = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz       = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .light_sleep_enable = true,
    };
    ESP_RETURN_ON_ERROR(esp_pm_configure(&pm), TAG, "esp_pm_configure");

    /* Last: without it apply() does nothing, and the lock taken above is
     * never let go. So whichever step fails, the chip stays awake. */
    s_apply = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_apply != NULL, ESP_ERR_NO_MEM, TAG, "no memory for the gate's lock");
    ESP_LOGI(TAG, "light sleep with Battery saver on, while the screen is dark and no computer is on USB;"
                  " awake until then");
    return ESP_OK;
}

#if !CONFIG_VOCAKEY_ENABLE_HID

/* Console: `sleep ...`
 *   sleep            what the gate says and why, and since the last `sleep`: the naps, the share of the time asleep, and
 *                    how far the tick count ran ahead of the clock; the levels of the pins a sleep depends on
 *   sleep window S   for S seconds the console's own cable is taken for a charger's, so that the chip sleeps with it
 *                    attached, if the screen is dark. The console's port is silent for that long (its pad is off) and
 *                    answers again when the window is over, which nothing can hurry. Then `sleep` for what happened
 *   sleep locks      ESP-IDF's table of power-management locks and the time spent in each mode
 *   sleep saver 0|1  Battery saver for the gate alone, as if the setting were that: nothing is stored, and the stored
 *                    one is back at the next save of the settings or restart. To measure the sleep on a device whose
 *                    setting is off (the default) and leave it so
 *   sleep amp 0|1    the speaker's amplifier in the quiet: kept on (0), or asleep with the audio path as the firmware
 *                    has it (1, and at every start). To measure what it costs; nothing is stored */
void sleep_gate_command(const char *a)
{
    static uint32_t naps0, refused0, gpio0, ticks0;
    static uint64_t asleep0;
    static int64_t at0;
    while (*a == ' ') {
        a++;
    }
    if (!strncmp(a, "window", 6)) {
        const int secs = atoi(a + 6);
        if (secs <= 0) {
            printf("sleep: window S, for S seconds\n");
            return;
        }
        printf("sleep: for %d s the console's port is silent and its cable taken for a charger's\n", secs);
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(100)); /* that line out to the computer first */
        window_begin();
        portENTER_CRITICAL(&s_mux);
        s.ignore_until_us = esp_timer_get_time() + (int64_t)secs * 1000000;
        portEXIT_CRITICAL(&s_mux);
        apply();
        return;
    }
    if (!strncmp(a, "saver", 5)) {
        const char *v = a + 5;
        while (*v == ' ') {
            v++;
        }
        if (*v != '0' && *v != '1') {
            printf("sleep: saver 0|1\n");
            return;
        }
        sleep_gate_saver(*v == '1');
        printf("sleep: Battery saver %s for the gate, until the next save or restart (nothing stored)\n",
               *v == '1' ? "on" : "off");
        return;
    }
    if (!strncmp(a, "amp", 3)) {
        const char *v = a + 3;
        while (*v == ' ') {
            v++;
        }
        if (*v != '0' && *v != '1') {
            printf("sleep: amp 0|1\n");
            return;
        }
        audio_capture_amp_kept(*v == '0');
        printf("sleep: the speaker's amplifier %s in the quiet, until a restart\n",
               *v == '0' ? "kept on" : "asleep with the audio path");
        return;
    }
    if (!strncmp(a, "locks", 5)) {
#if CONFIG_PM_PROFILING
        esp_pm_dump_locks(stdout);
#else
        printf("sleep: no lock table in this build (CONFIG_PM_PROFILING)\n");
#endif
        return;
    }
    sleepgate_in_t in;
    portENTER_CRITICAL(&s_mux);
    const int64_t now = esp_timer_get_time();
    inputs(&in, now);
    const uint32_t naps = s_naps, refused = s_refused, gpio = s_gpio_wakes;
    const uint64_t asleep = s_asleep_us;
    const bool quiet = s.quiet, locked = s.locked, spent = s.reset_spent;
    portEXIT_CRITICAL(&s_mux);
    printf("sleep: %s; quiet %d, lock %s; saver %d dark %d held %d, usb host %d power %d for %" PRIu32
           " ms, a computer on the bus %" PRIu32 " ms ago%s%s\n",
           sleepgate_name(sleepgate(&in)), quiet, locked ? "held" : "free", in.saver, in.dark, in.held, in.usb_host,
           in.usb_power, in.usb_power_ms, in.usb_bus_ms, spent ? " (by a reset, the next not believed)" : "",
           in.usb_ignored ? ", ignored" : "");
    const double secs = (now - at0) / 1e6;
    printf("sleep: in %.1f s: %" PRIu32 " naps (%.1f/s, %.1f ms each), asleep %.1f %%, %" PRIu32 " refused, %" PRIu32
           " woken by a pin; since the start %" PRIu32 " naps, %.1f s\n",
           secs, naps - naps0, secs > 0 ? (naps - naps0) / secs : 0.0,
           naps != naps0 ? (asleep - asleep0) / 1e3 / (naps - naps0) : 0.0,
           secs > 0 ? (asleep - asleep0) / 1e4 / secs : 0.0, refused - refused0, gpio - gpio0, naps, asleep / 1e6);
    /* The tick count is stepped forward by each sleep's length, a little too far: how far it ran ahead of the clock.
     * And the inputs that matter to a sleep, as they are now: BOOT, the panel's TE, the touch chip's interrupt */
    const uint32_t ticks = xTaskGetTickCount();
    printf("sleep: the tick count ran %+.2f %% against the clock; pins: BOOT %d, TE %d, touch %d; amplifier %d\n",
           now > at0 ? ((ticks - ticks0) * (1e6 / configTICK_RATE_HZ) / (double)(now - at0) - 1) * 100 : 0.0,
           gpio_get_level(BOOT_GPIO), gpio_get_level(GPIO_NUM_13), gpio_get_level(GPIO_NUM_21), (int)board_amp_on());
    naps0 = naps, refused0 = refused, gpio0 = gpio, asleep0 = asleep, at0 = now, ticks0 = ticks;
}

#endif
