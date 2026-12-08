#include "diagnostics.h"

#include <inttypes.h>

#include "app_sm.h"
#include "audio_capture.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ble_kbd.h"
#include "hid_kbd.h"
#include "psram_task.h"
#include "sleep_gate.h"

static const char *TAG = "diag";

#define REPORT_MS 5000

static volatile uint32_t s_ui, s_audio, s_sm;

void diag_beat_ui(void) { s_ui++; }
/* From the capture task at every read, and from whichever task wakes the
 * audio path (the beeper's, for a tone): two tasks, so not a plain ++. */
void diag_beat_audio(void) { __atomic_fetch_add(&s_audio, 1, __ATOMIC_RELAXED); }
void diag_beat_sm(void) { s_sm++; }

/* The UI beats once a frame (60 a second, 15 in Always On) and the audio task
 * every 5 ms, so over a 5 s window they should tick ~300 (~75) and ~1000
 * times. Zero means wedged, and wedged is the failure that hides behind a
 * healthy-looking log. Except the audio task's while the screen is dark: the
 * audio path is asleep then, and its task with it (audio_capture.h). In the
 * quiet (sleep_gate.h) the dark screen's frames are a second apart: 5 in a
 * window, still not zero. */
static void report_task(void *arg)
{
    (void)arg;

    uint32_t last_ui = 0, last_audio = 0, last_sm = 0;
    uint32_t last_naps = 0;
    uint64_t last_asleep_us = 0;
    int64_t last_us = esp_timer_get_time();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(REPORT_MS));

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
                      " | asleep %u%% in %" PRIu32 " naps, %" PRIu32 " s in all",
                 sm_state_name(app_sm_state()), d_ui, d_audio, d_sm, (unsigned)(in_free / 1024),
                 (unsigned)(in_block / 1024), (unsigned)(dma_free / 1024),
                 (unsigned)(dma_block / 1024), (unsigned)(ps_free / 1024),
                 hid_kbd_mounted() ? "up" : "down", ble_name[ble_kbd_status()],
                 asleep_pct, d_naps, (uint32_t)(asleep_us / 1000000));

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
