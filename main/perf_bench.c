/* The measurement harness's console commands (perf_bench.h,
 * test/device/README.md). Bring-up builds only: CMakeLists.txt compiles this
 * file and embeds the canned dictation only when CONFIG_VOCAKEY_ENABLE_HID is
 * off. */
#include "perf_bench.h"

#if PERF_HARNESS

#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app_sm.h"
#include "audio_capture.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hid_kbd.h"
#include "stt_client.h"
#include "ui.h"

static const char *TAG = "bench";

/* test/device/bench_speech.wav: 16 kHz mono 16-bit, one sentence at the
 * level the microphone gives speech (test/device/make_bench_clip.py). */
extern const uint8_t s_wav_start[] asm("_binary_bench_speech_wav_start");
extern const uint8_t s_wav_end[] asm("_binary_bench_speech_wav_end");

/* A request that has not answered after this long is reported as such (the
 * request's own timeout is 60 s). */
#define STT_WAIT_MS 75000
#define TYPE_WAIT_MS 180000

/* What the command asked the task for. Written by the command (the ui
 * worker) only while the task is idle, read by the task after the notify. */
enum { OP_STT, OP_LEVEL, OP_KBD };
static volatile bool s_running;
static int s_op, s_runs, s_secs, s_gap, s_db, s_kbd_text;
static TaskHandle_t s_task;

static const int16_t *s_speech; /* the sentence's samples, in flash */
static size_t s_speech_n;

/* ---------- The canned dictation ---------- */

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* Finds the samples in the embedded WAV. */
static bool speech_find(void)
{
    if (s_speech != NULL) {
        return true;
    }
    const uint8_t *p = s_wav_start, *end = s_wav_end;
    if (end - p < 12 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WAVE", 4) != 0) {
        return false;
    }
    bool fmt_ok = false;
    for (p += 12; end - p >= 8;) {
        const uint32_t len = rd32(p + 4);
        const uint8_t *body = p + 8;
        if (len > (uint32_t)(end - body)) {
            return false;
        }
        if (memcmp(p, "fmt ", 4) == 0 && len >= 16) {
            fmt_ok = rd16(body) == 1 && rd16(body + 2) == 1 && rd32(body + 4) == AUDIO_SAMPLE_RATE &&
                     rd16(body + 14) == 16;
        } else if (memcmp(p, "data", 4) == 0 && fmt_ok && ((uintptr_t)body & 1) == 0) {
            s_speech   = (const int16_t *)body;
            s_speech_n = len / sizeof(int16_t);
            return s_speech_n > 0;
        }
        p = body + len + (len & 1);
    }
    return false;
}

/* s_db louder, held at full scale. */
static void amplify(int16_t *pcm, size_t n)
{
    const float g = powf(10.0f, (float)s_db / 20.0f);
    for (size_t i = 0; i < n; i++) {
        const float v = (float)pcm[i] * g;
        pcm[i]        = v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : (int16_t)(v < 0.0f ? v - 0.5f : v + 0.5f);
    }
}

/* audio_clip_load()'s filler: the sentence as many whole times as fit, then
 * a quiet hiss (about -78 dBFS, like the clip's own pauses) to the length
 * asked for. Shorter than the sentence: its start. Then the gain asked for,
 * if any. */
static void fill_clip(int16_t *pcm, size_t n)
{
    size_t i = 0;
    if (n < s_speech_n) {
        memcpy(pcm, s_speech, n * sizeof(int16_t));
        i = n;
    }
    for (; n - i >= s_speech_n; i += s_speech_n) {
        memcpy(pcm + i, s_speech, s_speech_n * sizeof(int16_t));
    }
    uint32_t seed = 1;
    for (; i < n; i++) {
        seed = seed * 1103515245u + 12345u;
        pcm[i] = (int16_t)((int)((seed >> 8) & 15) - 7);
    }
    if (s_db != 0) {
        amplify(pcm, n);
    }
}

/* As a press does (hw_button.c): the CPU at full speed, then the screen lit,
 * which keeps it there. A dimmed or dark screen runs the CPU at 80 MHz
 * (ui_power.h), which a dictation, lit from its press, never does. A
 * dictation keeps the screen lit while it runs (its state); the bench leaves
 * the state alone, so it says so again, AWAKE_MS apart, while it waits. */
#define AWAKE_MS 1000

static void awake(void)
{
    ui_full_speed();
    ui_note_hw_button();
}

/* ---------- stt bench ---------- */

static void stt_runs(void)
{
    const size_t n = (size_t)s_secs * AUDIO_SAMPLE_RATE;
    ESP_LOGI(TAG, "stt: %d run(s) of a %d s clip, %d s apart, %+d dB", s_runs, s_secs, s_gap, s_db);
    int ok = 0, r;
    for (r = 1; r <= s_runs; r++) {
        if (r > 1) {
            vTaskDelay(pdMS_TO_TICKS(s_gap * 1000));
        }
        /* Checked before every run: a real press may have come meanwhile. */
        const app_state_t st = app_sm_state();
        if (st != ST_IDLE_READY || stt_busy()) {
            ESP_LOGW(TAG, "stt %d/%d: refused: the device is %s%s", r, s_runs, sm_state_name(st),
                     stt_busy() ? " and an upload is running" : "");
            break;
        }
        awake(); /* first: loading feeds the clip to the level stage, as a recording does */
        if (!audio_clip_load(fill_clip, n)) {
            ESP_LOGW(TAG, "stt %d/%d: refused: a recording is running or starting", r, s_runs);
            break;
        }
        const int64_t t0 = esp_timer_get_time();
        const esp_err_t err = app_sm_bench_upload();
        const bool alone = audio_clip_unload(); /* the clip is levelled, and the upload started */
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "stt %d/%d %d s: FAIL to start: %s", r, s_runs, s_secs, stt_error());
            stt_clear_error();
            break;
        }
        if (!alone) {
            ESP_LOGW(TAG, "stt %d/%d: a press came while this run levelled; its recording goes over the clip as it "
                     "uploads: not a measurement", r, s_runs);
        }
        for (int i = 1; stt_busy() && esp_timer_get_time() - t0 < (int64_t)STT_WAIT_MS * 1000; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
            if (i % (AWAKE_MS / 10) == 0) {
                awake();
            }
        }
        const int ms = (int)((esp_timer_get_time() - t0) / 1000);
        /* What was uploaded, levelled: two builds that level the same clip
         * the same way agree on this, byte for byte. */
        size_t len;
        const uint8_t *wav = audio_clip_wav(&len);
        ESP_LOGI(TAG, "stt %d/%d: levelled clip crc32 %08" PRIx32, r, s_runs, esp_rom_crc32_le(0, wav, len));
        switch (stt_bench_result()) {
        case EV_STT_OK:
            ok++;
            ESP_LOGI(TAG, "stt %d/%d %d s: OK in %d ms: \"%s\"", r, s_runs, s_secs, ms, stt_transcript());
            break;
        case EV_STT_EMPTY:
            ESP_LOGW(TAG, "stt %d/%d %d s: EMPTY in %d ms", r, s_runs, s_secs, ms);
            break;
        case EV_STT_FAIL:
            ESP_LOGW(TAG, "stt %d/%d %d s: FAIL in %d ms: %s", r, s_runs, s_secs, ms, stt_error());
            break;
        default:
            ESP_LOGW(TAG, "stt %d/%d %d s: NO ANSWER in %d ms", r, s_runs, s_secs, ms);
            break;
        }
        /* Not the next dictation's error to show (app_sm shows stt_error()). */
        stt_clear_error();
    }
    ESP_LOGI(TAG, "stt: done, %d of %d ok", ok, s_runs);
}

/* ---------- stt level ---------- */

/* The level stage alone on the canned clip, nothing uploaded: its time
 * without a connection running beside it, as often as wanted. Loading the
 * clip runs (and times) the part a recording runs as it goes; `levelled in`
 * is the part the release runs. */
static void level_runs(void)
{
    const size_t n = (size_t)s_secs * AUDIO_SAMPLE_RATE;
    ESP_LOGI(TAG, "level: %d run(s) of a %d s clip, %+d dB", s_runs, s_secs, s_db);
    int r;
    for (r = 1; r <= s_runs; r++) {
        const app_state_t st = app_sm_state();
        if (st != ST_IDLE_READY || stt_busy()) {
            ESP_LOGW(TAG, "level %d/%d: refused: the device is %s%s", r, s_runs, sm_state_name(st),
                     stt_busy() ? " and an upload is running" : "");
            break;
        }
        awake();
        if (!audio_clip_load(fill_clip, n)) {
            ESP_LOGW(TAG, "level %d/%d: refused: a recording is running or starting", r, s_runs);
            break;
        }
        audio_clip_level(); /* logs `levelled in`: what is left for the release */
        size_t len;
        const uint8_t *wav = audio_clip_wav(&len);
        ESP_LOGI(TAG, "level %d/%d: levelled clip crc32 %08" PRIx32, r, s_runs, esp_rom_crc32_le(0, wav, len));
        if (!audio_clip_unload()) {
            ESP_LOGW(TAG, "level %d/%d: a press waited for this run", r, s_runs);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, "level: done, %d of %d", r - 1, s_runs);
}

/* ---------- kbd type ---------- */

/* About 300 characters each, the length of a longish dictation. */
static const char *const KBD_TEXT[] = {
    /* ascii: what every layout types the same */
    "Dictation should feel instant: you hold the button, say what you mean, and let go. A moment later the words "
    "appear wherever the cursor is, spelled the way you would have typed them yourself, with commas, full stops "
    "and the odd question mark. Nothing else should change when the firmware gets faster.",
    /* intl: accents, dead keys and AltGr on the layouts that have them (de-accented on the rest) */
    "A\xc3\xa7\xc3\xa3o, cora\xc3\xa7\xc3\xa3o e p\xc3\xa3o: voc\xc3\xaa j\xc3\xa1 est\xc3\xa1 l\xc3\xa1? "
    "Gr\xc3\xb6\xc3\x9f" "e, \xc3\x9c" "berm\xc3\xa4\xc3\x9fig, \xc3\x84pfel und \xc3\x96l f\xc3\xbcr 5 \xe2\x82\xac. "
    "O\xc3\xb9 est la for\xc3\xaat ? L'\xc3\xa9l\xc3\xa8ve a re\xc3\xa7u \xc2\xab \xc3\xa7" "a \xc2\xbb. "
    "\xc2\xbfQu\xc3\xa9 tal? \xc2\xa1Ma\xc3\xb1" "ana! \xc3\x85sa s\xc3\xa5g tv\xc3\xa5 \xc3\xa4lgar p\xc3\xa5 "
    "\xc3\xb6n. \xc3\x88 cos\xc3\xac perch\xc3\xa9 \xc3\xa8 gi\xc3\xa0 pi\xc3\xb9 tardi. a@b.c [x] {y} \\ | ~",
};
static const char *const KBD_NAMES[] = {"ascii", "intl"};

static void kbd_run(void)
{
    const app_state_t st = app_sm_state();
    if (st != ST_IDLE_READY || app_sm_has_pending()) {
        /* A pending dictation: Undo would then backspace over the paragraph. */
        ESP_LOGW(TAG, "kbd: refused: the device is %s%s", sm_state_name(st),
                 app_sm_has_pending() ? " with a dictation waiting for Send or Undo" : "");
        return;
    }
    const hid_host_t host = hid_kbd_host();
    if (host == HID_HOST_NONE) {
        ESP_LOGW(TAG, "kbd: refused: no computer to type into");
        return;
    }
    const char *text = KBD_TEXT[s_kbd_text];
    ESP_LOGW(TAG, "kbd: TYPING the %s paragraph (%u bytes) into the computer over %s", KBD_NAMES[s_kbd_text],
             (unsigned)strlen(text), host == HID_HOST_USB ? "USB" : "Bluetooth");
    awake();
    const int64_t t0 = esp_timer_get_time();
    if (hid_kbd_type(text) != ESP_OK) {
        ESP_LOGW(TAG, "kbd: could not start typing");
        return;
    }
    /* hid_kbd_type() zeroes the count; the typing task sets it as it ends. */
    int units = 0;
    for (int i = 1;
         (units = hid_kbd_last_typed(NULL)) == 0 && esp_timer_get_time() - t0 < (int64_t)TYPE_WAIT_MS * 1000; i++) {
        vTaskDelay(pdMS_TO_TICKS(2));
        if (i % (AWAKE_MS / 2) == 0) {
            awake();
        }
    }
    const int ms = (int)((esp_timer_get_time() - t0) / 1000);
    if (units == 0) {
        ESP_LOGW(TAG, "kbd: no end of typing after %d ms (cut short?)", ms);
        return;
    }
    ESP_LOGI(TAG, "kbd: typed %d characters in %d ms, %.2f ms per character", units, ms, (double)ms / units);
}

/* ---------- The task and the commands ---------- */

/* Core 1 at the state machine's priority: the level stage runs here as it runs
 * on app_sm in a dictation. The stack is in PSRAM so the bench leaves internal
 * RAM as a dictation does; nothing here touches flash (no NVS). */
static void bench_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_op == OP_STT) {
            stt_runs();
        } else if (s_op == OP_LEVEL) {
            level_runs();
        } else {
            kbd_run();
        }
        s_running = false;
    }
}

static bool start(int op)
{
    if (s_running) {
        ESP_LOGW(TAG, "a bench is running; wait for its \"done\"");
        return false;
    }
    if (s_task == NULL &&
        xTaskCreatePinnedToCoreWithCaps(bench_task, "perf_bench", 4096, NULL, 5, &s_task, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_task = NULL;
        ESP_LOGE(TAG, "no memory for the bench task");
        return false;
    }
    s_op      = op;
    s_running = true;
    xTaskNotifyGive(s_task);
    return true;
}

void perf_stt_command(const char *args)
{
    int runs = 1, secs = 5, gap = 3, db = 0;
    const bool bench = strncmp(args, "bench", 5) == 0 && (args[5] == '\0' || args[5] == ' ');
    const bool level = strncmp(args, "level", 5) == 0 && (args[5] == '\0' || args[5] == ' ');
    if (strcmp(args, "format wav") == 0 || strcmp(args, "format auto") == 0) {
        stt_bench_force_wav(args[7] == 'w');
        ESP_LOGI(TAG, "stt format: the bench uploads %s", args[7] == 'w' ? "WAV everywhere" : "as a dictation does");
        return;
    }
    if (!bench && !level) {
        ESP_LOGI(TAG, "stt bench [RUNS [SECONDS [GAP [DB]]]] -- uploads the canned dictation; never types");
        ESP_LOGI(TAG, "stt level [RUNS [SECONDS [DB]]] -- levels it, uploads nothing");
        ESP_LOGI(TAG, "stt format wav|auto -- the bench's uploads as WAV everywhere, or as a dictation's");
        return;
    }
    if (bench) {
        (void)sscanf(args + 5, "%d %d %d %d", &runs, &secs, &gap, &db);
    } else {
        (void)sscanf(args + 5, "%d %d %d", &runs, &secs, &db);
    }
    if (runs < 1 || runs > 50 || secs < 1 || secs > 60 || gap < 0 || gap > 600 || db < 0 || db > 40) {
        ESP_LOGW(TAG, "stt %s: RUNS 1..50, SECONDS 1..60, GAP 0..600, DB 0..40", bench ? "bench" : "level");
        return;
    }
    if (!speech_find()) {
        ESP_LOGE(TAG, "stt bench: the embedded clip is not a 16 kHz mono 16-bit WAV");
        return;
    }
    s_runs = runs, s_secs = secs, s_gap = gap, s_db = db;
    start(bench ? OP_STT : OP_LEVEL);
}

void perf_kbd_command(const char *args)
{
    int which = -1;
    if (strncmp(args, "type", 4) == 0 && (args[4] == '\0' || args[4] == ' ')) {
        const char *w = args + 4;
        while (*w == ' ') w++;
        which = *w == '\0' || strcmp(w, "ascii") == 0 ? 0 : strcmp(w, "intl") == 0 ? 1 : -1;
    }
    if (which < 0) {
        ESP_LOGI(TAG, "kbd type [ascii|intl] -- TYPES a paragraph into the paired computer");
        return;
    }
    s_kbd_text = which;
    start(OP_KBD);
}

#endif /* PERF_HARNESS */
