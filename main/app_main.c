/* VocaKey.
 *
 * Boot order is load-bearing.
 *
 * The screen comes up FIRST. Halo (ui_init) creates the I2C bus that the PMIC,
 * the codec and the accelerometer share, powers the panel and the touch chip
 * through the IO expander, and on the way switches every AXP2101 LDO off --
 * including ALDO1, the microphone's rail. So the PMIC is set up straight
 * after it, and audio only after that.
 *
 * TinyUSB comes up LAST. Installing it hands the USB PHY from the
 * USB-Serial-JTAG controller to the OTG controller, so every log line up to
 * that point arrives on the port you flashed from, and everything after it on
 * the composite CDC interface. Reattach the monitor when the device
 * re-enumerates. */
#include "app_sm.h"
#include "audio_capture.h"
#include "beeper.h"
#include "ble_kbd.h"
#include "board.h"
#include "config_store.h"
#include "diagnostics.h"
#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hid_kbd.h"
#include "hw_button.h"
#include "net_wifi.h"
#include "nvs_flash.h"
#include "orient.h"
#include "pmic.h"
#include "sleep_gate.h"
#include "ui.h"

static const char *TAG = "main";

/* The rails and the I2C devices need a moment after the AXP2101 lets go. */
#define POWER_SETTLE_MS 200

void app_main(void)
{
    /* Our own tags to DEBUG; everyone else stays at INFO so the console is
     * readable. CONFIG_LOG_MAXIMUM_LEVEL_DEBUG is what keeps the ESP_LOGD calls
     * from being stripped at compile time. */
    for (const char *const *tag = (const char *const[]){"ui", "sm", "audio", "stt", "hid", "beep",
                                                        "diag", "prov", "net", "pmic", "button", "ble", "orient", "board", "sleep", NULL};
         *tag != NULL; tag++) {
        esp_log_level_set(*tag, ESP_LOG_DEBUG);
    }

    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "VocaKey %s (idf %s)", app->version, app->idf_ver);
    ESP_LOGI(TAG, "PSRAM free: %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    /* Before any driver starts: ESP-IDF's power management, configured so
     * that all it ever does is put the chip to sleep, and only once the gate
     * lets it (sleep_gate.h: Battery saver on, the screen dark, no computer
     * on USB). Not fatal: without it the chip never sleeps, as before. */
    if (sleep_gate_init() != ESP_OK) {
        ESP_LOGE(TAG, "no light sleep: the chip stays awake while the screen is dark");
    }

    vTaskDelay(pdMS_TO_TICKS(POWER_SETTLE_MS));

    /* NVS before anything else: the screen reads its brightness from it for
     * the very first frame, and Wi-Fi and Bluetooth keep their state there. */
    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs);
    nvs_stats_t room;
    if (nvs_get_stats(NULL, &room) == ESP_OK) {
        ESP_LOGI(TAG, "NVS: %u of %u entries used, %u free", (unsigned)room.used_entries,
                 (unsigned)room.total_entries, (unsigned)room.free_entries);
    }

    /* The panel, the touch chip and the shared I2C bus. If the display engine
     * refuses to start (it does that once after two crash resets in a row)
     * there is no screen; the I2C bus is then made here, so that the PMIC,
     * the microphone, the buttons and the radios still work, and the next
     * start is a normal one. */
    const bool have_ui = ui_init() == ESP_OK;
    if (!have_ui) {
        ESP_LOGE(TAG, "the display engine did not start; running without a screen");
        (void)board_i2c_create(); /* the bus it would have made */
    }
    ESP_LOGI(TAG, "internal heap after display: %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));

    /* What each wired pin does in a light sleep: stay as it is (board.h).
     * After the screen: on its way up Halo clears any wake-up left on BOOT
     * and the touch chip's interrupt by a crash (gpio_wakeup_disable()),
     * which also hands those two pins back to ESP-IDF's "not connected". */
    board_sleep_pins();

    /* Asserts ALDO1, the codec's analog rail, which the display engine has
     * just switched off. Idempotent: the state machine calls it again as its
     * first action and gets the cached result, so the UI can still report
     * what happened. */
    pmic_status_t pmic;
    if (pmic_init(&pmic) != ESP_OK) {
        ESP_LOGE(TAG, "PMIC not found; continuing, but the microphone may be silent");
    }

    /* Why this start happened: the chip's own reason, and the power chip's
     * account of the last power-on and power-off, which pmic_init() has just
     * read. Once, here; the log, the reporter's line and About go by it. */
    diag_reset_init();

    /* netif, the event loop, and esp_wifi_init(). Whether the radio then comes
     * up as a station or as the setup access point is the state machine's
     * decision, driven by whether an SSID is stored. */
    ESP_ERROR_CHECK(net_init_common());

    app_config_t cfg;
    ESP_ERROR_CHECK(config_load(&cfg));

    app_sm_start(&cfg);

    /* Which way up, and the accelerometer for auto-flip. Not fatal: without
     * the sensor, the two fixed ways still work. */
    if (orient_start(cfg.orientation) != ESP_OK) {
        ESP_LOGE(TAG, "orientation task failed to start");
    }

    /* ALDO1 is already asserted, so the codec can be opened straight away. */
    const esp_err_t err = audio_capture_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "audio bring-up failed: %s", esp_err_to_name(err));
        ui_set_error("Microphone error");
    }

    /* After audio: microphone first, then speaker, is the order the ES8311's
     * two halves are known to come up in. Opening the speaker resets the
     * microphone's gain on the shared chip, so it is set again right after. */
    beeper_init();
    if (err == ESP_OK) {
        audio_capture_apply_gain();
    }

    /* After the beeper, so the very first press already clicks. Not fatal:
     * the on-screen button still works without it. */
    if (hw_button_start() != ESP_OK) {
        ESP_LOGE(TAG, "BOOT button unavailable; use the on-screen button");
    }

#if CONFIG_VOCAKEY_ENABLE_BLE
    /* The Bluetooth keyboard, if it is switched on (Settings -> Bluetooth).
     * Before TinyUSB, so its bring-up still logs on the port you flashed from.
     * After NVS, because bonds live there. The controller takes internal RAM,
     * the one resource this board is short of, so say exactly how much. */
    ui_prefs_t prefs;
    (void)config_load_ui_prefs(&prefs);
    hid_kbd_set_bluetooth(prefs.bluetooth);
    if (prefs.bluetooth) {
        const size_t before_ble = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        ble_kbd_begin(true); /* starts the stack, here and now */
        ESP_LOGI(TAG, "Bluetooth took %u KB internal; %u KB left (largest block %u KB)",
                 (unsigned)((before_ble - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)) / 1024),
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
    } else {
        ble_kbd_begin(false);
        ESP_LOGI(TAG, "Bluetooth is switched off; its stack is not started");
    }
#endif

#if CONFIG_VOCAKEY_HID_DELAY_MS > 0
    /* Debug: keep the USB-Serial-JTAG console alive a while longer, because the
     * next line takes it away and everything interesting happens before then. */
    ESP_LOGW(TAG, "holding TinyUSB back for %d ms so the boot console survives",
             CONFIG_VOCAKEY_HID_DELAY_MS);
    vTaskDelay(pdMS_TO_TICKS(CONFIG_VOCAKEY_HID_DELAY_MS));
#endif

    /* Last, and deliberately so: this is the line that costs us the
     * USB-Serial-JTAG console. Everything worth watching has already logged. */
    hid_kbd_set_layout(config_kbd_layout(&cfg));
    ESP_ERROR_CHECK(hid_kbd_start());

    ESP_ERROR_CHECK(diag_start());

    ESP_LOGI(TAG, "boot complete, free heap %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}
