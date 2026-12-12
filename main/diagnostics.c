#include "diagnostics.h"

#include <inttypes.h>

#include "app_sm.h"
#include "audio_capture.h"
#include "core/quietgrid.h"
#include "core/resetwhy.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ble_kbd.h"
#include "hid_kbd.h"
#include "pmic.h"
#include "psram_task.h"
#include "sleep_gate.h"

static const char *TAG = "diag";

#define REPORT_MS 5000
_Static_assert(REPORT_MS % QUIET_GRID_MS == 0, "on the quiet's grid (sleep_gate.h)");

static volatile uint32_t s_ui, s_audio, s_sm;

void diag_beat_ui(void) { s_ui++; }
/* From the capture task at every read, and from whichever task wakes the
 * audio path (the beeper's, for a tone): two tasks, so not a plain ++. */
void diag_beat_audio(void) { __atomic_fetch_add(&s_audio, 1, __ATOMIC_RELAXED); }
void diag_beat_sm(void) { s_sm++; }

/* Why the chip last started, as diag_reset_init() found it: the log's words
 * and About's. Written once, by the main task at boot; the reporter and the
 * screen only read them. The words are in PSRAM, which has the room. */
static EXT_RAM_BSS_ATTR char s_reset_tag[RESETWHY_TAG_CAP];
static const char *volatile s_reset_phrase;

/* esptool starts what it has just flashed with a reset that the chip reports
 * exactly as a power-on, RTC memory emptied and all (seen on the board:
 * reason 1, ROM code 0x01). And the chip's own resets of that kind, by its
 * super watchdog or its brownout reset, report the same. What tells them
 * apart is gathered here and judged in core/resetwhy.c
 * (resetwhy_classify()), which has the rule and its tests:
 *
 * The power chip's mark (pmic_power_sources()): whether it has switched the
 * board on since the last start.
 *
 * The power chip's spare byte (pmic_note()): that a computer had asked for
 * the bootloader (diag_note_update()). Taken at every start, so that it
 * counts for the one start after it.
 *
 * Whether USB power is there, and whether RTC memory came through whole: it
 * is neither loaded nor zeroed at a start, and a word and its complement
 * written there at every start survive anything but a power-off and
 * esptool's reset. Only a bring-up build goes by these two, to call its own
 * flashes flashes (esptool resets it into the bootloader with no request to
 * leave a note). A shipping build never guesses: a charger is USB power too,
 * and a fault on one must not read as a flash. */
#define NOTE_UPDATE 0x55u       /* 'U' */
#define RTC_KEPT    0x4B455054u /* "KEPT" */
static RTC_NOINIT_ATTR uint32_t s_rtc_mark, s_rtc_mark_inv;

void diag_note_update(void) { pmic_note(NOTE_UPDATE); }

/* esp_reset_reason() in core's words, one for one. */
static resetwhy_esp_t esp_reason(esp_reset_reason_t esp)
{
    switch (esp) {
    case ESP_RST_POWERON:  return RESETWHY_ESP_POWERON;
    case ESP_RST_SW:       return RESETWHY_ESP_SOFTWARE;
    case ESP_RST_PANIC:    return RESETWHY_ESP_PANIC;
    case ESP_RST_INT_WDT:  return RESETWHY_ESP_INT_WDT;
    case ESP_RST_TASK_WDT: return RESETWHY_ESP_TASK_WDT;
    case ESP_RST_WDT:      return RESETWHY_ESP_WDT;
    case ESP_RST_BROWNOUT: return RESETWHY_ESP_BROWNOUT;
    case ESP_RST_USB:
    case ESP_RST_JTAG:     return RESETWHY_ESP_USB;
    default:               return RESETWHY_ESP_UNKNOWN;
    }
}

void diag_reset_init(void)
{
    const esp_reset_reason_t esp = esp_reset_reason();
    /* What the last run left, which counts for this start and no other. */
    const bool rtc_kept = s_rtc_mark == RTC_KEPT && s_rtc_mark_inv == ~RTC_KEPT;
    s_rtc_mark     = RTC_KEPT;
    s_rtc_mark_inv = ~RTC_KEPT;
    const uint8_t note = pmic_note_take();

    resetwhy_t why = {.rom = (uint8_t)esp_rom_get_reset_reason(0)};
    bool switched_on = true;
    why.pmic = pmic_power_sources(&why.pmic_on, &why.pmic_off, &switched_on);
    const resetwhy_evidence_t evidence = {
        .esp         = esp_reason(esp),
        .rom         = why.rom,
        .pmic        = why.pmic,
        .switched_on = switched_on,
        .update      = note == NOTE_UPDATE,
        .usb         = pmic_vbus_present(),
        .rtc_kept    = rtc_kept,
#if !CONFIG_VOCAKEY_ENABLE_HID
        .guess_flash = true, /* a bring-up build */
#endif
    };
    why.chip = resetwhy_classify(&evidence);

    resetwhy_tag(&why, s_reset_tag, sizeof(s_reset_tag));
    s_reset_phrase = resetwhy_phrase(&why);
    ESP_LOGI(TAG, "last reset: %s (esp_reset_reason %d, rom 0x%02x, rtc memory %s, usb power %s)", s_reset_tag,
             (int)esp, why.rom, rtc_kept ? "kept" : "lost", evidence.usb ? "there" : "not there");
    if (note != 0) {
        /* Said whatever came of it: a note that did not make this start an
         * update was left by a request whose flash never came, or whose
         * first start did not get this far. */
        ESP_LOGI(TAG, "the power chip's note was 0x%02X%s%s", note,
                 evidence.update ? ": a computer had asked for the bootloader" : "",
                 evidence.update && why.chip != RESETWHY_UPDATE ? ", before another start than this" : "");
    }

    /* The power chip's two registers in words, whatever the reset was: they
     * are its record of the last power-on, and of a power-off that may be an
     * older one (core/resetwhy.h). */
    if (why.pmic) {
        char words[160];
        ESP_LOGI(TAG, "power chip: it has %s the board on since the last start",
                 switched_on ? "switched" : "not switched");
        resetwhy_pmic_on(why.pmic_on, words, sizeof(words));
        ESP_LOGI(TAG, "power chip: last switched on by %s (0x20 = 0x%02X)", words, why.pmic_on);
        resetwhy_pmic_off(why.pmic_off, words, sizeof(words));
        ESP_LOGI(TAG, "power chip: last off for %s (0x21 = 0x%02X, kept until it loses all power)", words,
                 why.pmic_off);
    } else {
        ESP_LOGW(TAG, "power chip: what switched the board on and off did not read");
    }
}

const char *diag_reset_phrase(void)
{
    const char *const phrase = s_reset_phrase;
    return phrase != NULL ? phrase : resetwhy_phrase(&(resetwhy_t){.chip = RESETWHY_UNKNOWN});
}

/* The UI beats once a frame (60 a second, 15 in Always On) and the audio task
 * every 5 ms, so over a 5 s window they should tick ~300 (~75) and ~1000
 * times. Zero means wedged, and wedged is the failure that hides behind a
 * healthy-looking log. Except the audio task's while the screen is dark: the
 * audio path is asleep then, and its task with it (audio_capture.h). In the
 * quiet (sleep_gate.h) the dark screen's frames are a second apart: 5 in a
 * window, still not zero. The line itself then comes on the quiet's grid, at
 * a wake-up the frame makes anyway; the first window of a quiet is 2.5 to
 * 7.5 s long for that (its counts are still called "/5s"), and never short
 * enough to hold no frame. */
static void report_task(void *arg)
{
    (void)arg;

    uint32_t last_ui = 0, last_audio = 0, last_sm = 0;
    uint32_t last_naps = 0;
    uint64_t last_asleep_us = 0;
    int64_t last_us = esp_timer_get_time();

    for (;;) {
        vTaskDelay(sleep_gate_is_quiet() ? quietgrid_wait_long(xTaskGetTickCount(), pdMS_TO_TICKS(REPORT_MS))
                                         : pdMS_TO_TICKS(REPORT_MS));

        /* Asleep or not, before the beats and in this order: a wake beats
         * before it says the path is up, so a path found up here has its
         * beat in the count read next. The other way round, a wake between
         * the two looks would read as a microphone up for five seconds with
         * not one read. */
        const bool audio_asleep = audio_capture_asleep();
        const uint32_t ui = s_ui, audio = s_audio, sm = s_sm;
        const uint32_t d_ui = ui - last_ui, d_audio = audio - last_audio, d_sm = sm - last_sm;
        last_ui = ui;
        last_audio = audio;
        last_sm = sm;

        const size_t in_free  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        const size_t in_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        const size_t ps_free  = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        static const char *const ble_name[] = {"off", "pairable", "connected"};
        const size_t dma_free  = heap_caps_get_free_size(MALLOC_CAP_DMA);
        const size_t dma_block = heap_caps_get_largest_free_block(MALLOC_CAP_DMA);

        /* The chip's sleep (sleep_gate.h): the share of the time since the
         * last line, the naps it took, and the sum since the start. The
         * last is what a shipping build has to show for a night on a
         * charger: its console is a computer's, and with a computer on the
         * cable it does not sleep. */
        uint32_t naps;
        uint64_t asleep_us;
        sleep_gate_stats(&naps, &asleep_us);
        const int64_t now_us = esp_timer_get_time();
        const int64_t d_us = now_us - last_us;
        const unsigned asleep_pct = d_us > 0 ? (unsigned)((asleep_us - last_asleep_us) * 100 / (uint64_t)d_us) : 0;
        const uint32_t d_naps = naps - last_naps;
        last_naps = naps;
        last_asleep_us = asleep_us;
        last_us = now_us;

        ESP_LOGI(TAG, "%s | ui %" PRIu32 "/5s audio %" PRIu32 "/5s sm %" PRIu32
                      " | heap %uK (blk %uK) dma %uK (blk %uK) psram %uK | host %s, ble %s"
                      " | asleep %u%% in %" PRIu32 " naps, %" PRIu32 " s in all | reset: %s",
                 sm_state_name(app_sm_state()), d_ui, d_audio, d_sm, (unsigned)(in_free / 1024),
                 (unsigned)(in_block / 1024), (unsigned)(dma_free / 1024),
                 (unsigned)(dma_block / 1024), (unsigned)(ps_free / 1024),
                 hid_kbd_mounted() ? "up" : "down", ble_name[ble_kbd_status()],
                 asleep_pct, d_naps, (uint32_t)(asleep_us / 1000000), s_reset_tag);

        /* Name the wedged task rather than leaving it to be inferred from
         * timestamps thirty minutes later. */
        if (d_ui == 0) {
            ESP_LOGE(TAG, "THE UI HAS NOT RUN A FRAME FOR %d ms -- touch is dead, the screen is frozen",
                     REPORT_MS);
        }
        if (d_audio == 0 && !audio_asleep) {
            ESP_LOGE(TAG, "audio capture task has not run for %d ms -- the microphone is dead",
                     REPORT_MS);
        }
        if (in_block < 8 * 1024) {
            ESP_LOGW(TAG, "internal heap fragmented: largest block only %u bytes",
                     (unsigned)in_block);
        }
    }
}

esp_err_t diag_start(void)
{
    /* Priority 1: below everything it watches, so a busy system starves this
     * task rather than the work it is reporting on. Its stack is in PSRAM
     * (psram_task.h): never start a flash operation (NVS...) from this task. */
    const BaseType_t ok = task_create_psram_stack(report_task, "diag", 3072, NULL, 1, NULL, 0);
    return ok == pdPASS ? ESP_OK : ESP_FAIL;
}
