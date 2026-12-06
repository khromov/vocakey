/* The audio tap: copies every clip sent for transcription, and what the
 * service made of it, to scripts/audio-tap/server.py on the developer's
 * computer, where it can be listened to and compared.
 *
 * Built only by scripts/audio-tap/build.sh. It changes no file in main/: the
 * linker's --wrap (CMakeLists.txt here) routes seven calls through this file.
 *
 *   stt_start()                   app_sm.c -> stt_client.c
 *       start the clock; the request connects while the clip is levelled
 *   stt_body_ready()              app_sm.c -> stt_client.c
 *       the clip is levelled and goes out now: copy it
 *   app_sm_post()                 stt_client.c -> app_sm.c
 *       on EV_STT_OK / EV_STT_EMPTY / EV_STT_FAIL, copy the transcript or
 *       the error
 *   esp_codec_dev_set_in_gain()   audio_capture.c -> esp_codec_dev
 *       note the microphone gain, or replace it (build.sh --gain)
 *   cleanup_stream_begin()        audio_capture.c -> core/cleanup.c
 *   cleanup_stream_feed()             the level stage, which high-passes the
 *   cleanup_stream_finish()           samples as they are recorded: keep them
 *       as they were before, chunk by chunk on the capture task, and what
 *       the levelling did at the release, so the page can play both
 *
 * --wrap redirects only references between object files. All seven calls
 * cross one, so every call that matters is caught.
 *
 * A clip goes to the tap task once it has both its copy and its result,
 * which come in either order: a request that fails to connect reports
 * before its clip is levelled. It goes out after the transcription has
 * finished, never alongside it, so the tap does not compete with the real
 * upload for the radio. What it does add is one PSRAM-to-PSRAM copy of the
 * clip on the state machine's task (milliseconds; logged), just after the
 * upload has been told to send it: both only read it.
 *
 * Wire format, one POST per clip to AUDIO_TAP_URL:
 *   X-Tap-Meta-Length: n
 *   body = n bytes of UTF-8 JSON, then the WAV exactly as it was uploaded,
 *   then, if the JSON has "raw_bytes", that many bytes of a second WAV: the
 *   same clip before the levelling. */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_sm.h"
#include "beeper.h"
#include "core/cleanup.h"
#include "core/jsonesc.h"
#include "core/wav.h"
#include "esp_app_desc.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "stt_client.h"

static const char *TAG = "tap";

#define QUEUE_DEPTH 4
#define CHUNK       4096
#define TIMEOUT_MS  10000

typedef struct {
    uint8_t *wav;
    size_t wav_len;
    int64_t started_us;
    int64_t stt_ms;
    bool beep;
    char model[CONFIG_STT_MODEL_CAP];
    char language[CONFIG_STT_LANGUAGE_CAP];
    const char *status; /* a string literal */
    char *error;        /* PSRAM copies, owned by the clip */
    char *transcript;
    uint8_t *raw;       /* the clip before the levelling, as a WAV; or NULL */
    size_t raw_len;
    cleanup_report_t level;
    int level_ms;
    int parts; /* of the copy and the result, how many are still to come; under s_parts_lock */
} tap_clip_t;

static QueueHandle_t s_queue;
/* The clip whose transcription is in flight. Set on the state machine's task,
 * taken on the transcription task; atomic_exchange makes the hand-over safe. */
static _Atomic(tap_clip_t *) s_pending;
/* The clip whose upload has started but not yet been told to send it (it is
 * being levelled), and its WAV. Only on the task that uploads: the state
 * machine's, or `stt bench`'s while the machine is idle. */
static tap_clip_t *s_filling;
static const uint8_t *s_filling_wav;
static size_t s_filling_len;
/* tap_clip_t.parts: the clips are in PSRAM, the lock in internal RAM. */
static portMUX_TYPE s_parts_lock = portMUX_INITIALIZER_UNLOCKED;

/* Written once at boot by audio_capture_start(), before any clip exists. */
static float s_gain_requested_db = -1000.0f;
static float s_gain_applied_db   = -1000.0f;

/* The levelling of the clip about to be uploaded: set in
 * cleanup_stream_finish(), taken by stt_body_ready(), both on the state
 * machine's task. */
static uint8_t *s_raw;
static size_t s_raw_len;
static cleanup_report_t s_level;
static int s_level_ms = -1;

/* The samples as recorded, before the level stage high-passes them: copied in
 * cleanup_stream_feed(), on the capture task while a recording runs (or the
 * bench's, loading its clip), into one-second PSRAM blocks taken as they
 * fill. cleanup_stream_finish() makes them s_raw, and stt_start() the copy of
 * a clip whose upload could not start; cleanup_stream_begin() drops what a
 * clip that got to neither left. All three on the state machine's task (or
 * the bench's) while nothing is fed; the capture task runs on the same core
 * at a higher priority, so it never feeds halfway through one. */
#define RAW_BLOCK  16000 /* samples */
#define RAW_BLOCKS 121   /* a little over AUDIO_MAX_SECONDS */
static int16_t *s_raw_block[RAW_BLOCKS];
static size_t s_raw_fed;
static bool s_raw_lost;

/* Every block back to the heap, and the count back to none. */
static void raw_drop(void)
{
    for (size_t b = 0; b < RAW_BLOCKS; b++) {
        heap_caps_free(s_raw_block[b]);
        s_raw_block[b] = NULL;
    }
    s_raw_fed  = 0;
    s_raw_lost = false;
}

/* The first n samples fed, as they were, behind the WAV header given
 * (WAV_HEADER_SIZE bytes): a WAV in PSRAM, or NULL if some were lost or there
 * is no PSRAM for it. The blocks go back to the heap either way, those past
 * the n-th sample (a cut took them off) before the WAV is taken, so that it
 * has their room. */
static uint8_t *raw_take(const uint8_t *header, size_t n)
{
    for (size_t b = (n + RAW_BLOCK - 1) / RAW_BLOCK; b < RAW_BLOCKS; b++) {
        heap_caps_free(s_raw_block[b]);
        s_raw_block[b] = NULL;
    }
    uint8_t *wav = NULL;
    if (!s_raw_lost && n <= s_raw_fed) {
        wav = heap_caps_malloc(WAV_HEADER_SIZE + n * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    }
    if (wav != NULL) {
        memcpy(wav, header, WAV_HEADER_SIZE);
        for (size_t i = 0; i < n; i += RAW_BLOCK) {
            memcpy(wav + WAV_HEADER_SIZE + i * sizeof(int16_t), s_raw_block[i / RAW_BLOCK],
                   (n - i < RAW_BLOCK ? n - i : RAW_BLOCK) * sizeof(int16_t));
        }
    }
    raw_drop();
    return wav;
}

/* ---- the clip ------------------------------------------------------------ */

static char *psram_strdup(const char *s)
{
    const size_t n = strlen(s) + 1;
    char *copy     = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (copy != NULL) {
        memcpy(copy, s, n);
    }
    return copy;
}

static void clip_free(tap_clip_t *clip)
{
    if (clip != NULL) {
        heap_caps_free(clip->wav);
        heap_caps_free(clip->error);
        heap_caps_free(clip->transcript);
        heap_caps_free(clip->raw);
        heap_caps_free(clip);
    }
}

/* ---- JSON ---------------------------------------------------------------- */

typedef struct {
    char *p;
    size_t len;
    size_t cap;
    bool ok;
} jbuf_t;

static void jb_raw(jbuf_t *b, const char *s)
{
    const size_t n = strlen(s);
    if (!b->ok || b->len + n >= b->cap) {
        b->ok = false;
        return;
    }
    memcpy(b->p + b->len, s, n + 1);
    b->len += n;
}

static void jb_str(jbuf_t *b, const char *key, const char *val)
{
    jb_raw(b, ",\"");
    jb_raw(b, key);
    jb_raw(b, "\":\"");
    if (b->ok) {
        const int n = json_escape(val, strlen(val), b->p + b->len, b->cap - b->len);
        if (n < 0) {
            b->ok = false;
        } else {
            b->len += (size_t)n;
        }
    }
    jb_raw(b, "\"");
}

static void jb_fmt(jbuf_t *b, const char *key, const char *fmt, double val)
{
    char num[32];
    snprintf(num, sizeof(num), fmt, val);
    jb_raw(b, ",\"");
    jb_raw(b, key);
    jb_raw(b, "\":");
    jb_raw(b, num);
}

/* PSRAM, caller frees. NULL if out of memory. */
static char *clip_meta(const tap_clip_t *clip, size_t *len)
{
    /* json_escape() writes at most 6 bytes per input byte (\u00XX). */
    const size_t strings = 400 + strlen(clip->model) + strlen(clip->language) + strlen(clip->error) +
                           strlen(clip->transcript) + sizeof(AUDIO_TAP_VARIANT);
    jbuf_t b = {.cap = 6 * strings + 512, .ok = true};
    b.p      = heap_caps_malloc(b.cap, MALLOC_CAP_SPIRAM);
    if (b.p == NULL) {
        return NULL;
    }
    b.p[0] = '\0';

    jb_raw(&b, "{\"v\":1");
    jb_str(&b, "variant", AUDIO_TAP_VARIANT);
    jb_str(&b, "fw", esp_app_get_description()->version);
    jb_str(&b, "model", clip->model);
    jb_str(&b, "language", clip->language);
    jb_str(&b, "status", clip->status);
    jb_str(&b, "error", clip->error);
    jb_str(&b, "transcript", clip->transcript);
    jb_fmt(&b, "stt_ms", "%.0f", (double)clip->stt_ms);
    if (s_gain_applied_db > -999.0f) {
        jb_fmt(&b, "gain_db", "%.1f", s_gain_applied_db);
        jb_fmt(&b, "gain_firmware_db", "%.1f", s_gain_requested_db);
    }
    jb_raw(&b, clip->beep ? ",\"beep_trimmed\":true" : ",\"beep_trimmed\":false");
    if (clip->raw != NULL) {
        jb_fmt(&b, "raw_bytes", "%.0f", (double)clip->raw_len);
    }
    if (clip->level_ms >= 0) {
        jb_fmt(&b, "level_ms", "%.0f", (double)clip->level_ms);
        jb_fmt(&b, "level_gain_db", "%.1f", clip->level.gain_db);
        jb_fmt(&b, "level_speech_dbfs", "%.1f", clip->level.speech_dbfs);
        jb_fmt(&b, "level_noise_dbfs", "%.1f", clip->level.noise_dbfs);
        jb_fmt(&b, "level_limited", "%.0f", (double)clip->level.limited);
    }
    jb_fmt(&b, "uptime_s", "%.0f", (double)(esp_timer_get_time() / 1000000));
    jb_fmt(&b, "internal_free", "%.0f", (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    jb_raw(&b, "}");

    if (!b.ok) {
        heap_caps_free(b.p);
        return NULL;
    }
    *len = b.len;
    return b.p;
}

/* ---- sending ------------------------------------------------------------- */

static bool write_all(esp_http_client_handle_t c, const void *data, size_t len)
{
    const char *p = data;
    size_t sent   = 0;
    while (sent < len) {
        const size_t want = (len - sent) > CHUNK ? CHUNK : (len - sent);
        const int n       = esp_http_client_write(c, p + sent, (int)want);
        if (n <= 0) {
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static void send_clip(const tap_clip_t *clip)
{
    size_t meta_len = 0;
    char *meta      = clip_meta(clip, &meta_len);
    if (meta == NULL) {
        ESP_LOGW(TAG, "out of memory for the clip's metadata; dropped");
        return;
    }

    const esp_http_client_config_t cfg = {
        .url        = AUDIO_TAP_URL,
        .method     = HTTP_METHOD_POST,
        .timeout_ms = TIMEOUT_MS,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) {
        heap_caps_free(meta);
        ESP_LOGW(TAG, "HTTP init failed; clip dropped");
        return;
    }

    char meta_len_str[16];
    snprintf(meta_len_str, sizeof(meta_len_str), "%u", (unsigned)meta_len);
    esp_http_client_set_header(c, "Content-Type", "application/x-vocakey-clip");
    esp_http_client_set_header(c, "X-Tap-Meta-Length", meta_len_str);

    const int64_t t0 = esp_timer_get_time();
    int status       = -1;
    if (esp_http_client_open(c, (int)(meta_len + clip->wav_len + clip->raw_len)) == ESP_OK &&
        write_all(c, meta, meta_len) && write_all(c, clip->wav, clip->wav_len) &&
        (clip->raw == NULL || write_all(c, clip->raw, clip->raw_len)) &&
        esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
    }
    const unsigned ms = (unsigned)((esp_timer_get_time() - t0) / 1000);

    if (status == 200) {
        ESP_LOGI(TAG, "sent %u bytes (%s) in %u ms; internal heap free %u", (unsigned)clip->wav_len,
                 clip->status, ms, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    } else if (status > 0) {
        ESP_LOGW(TAG, "%s answered HTTP %d; clip dropped", AUDIO_TAP_URL, status);
    } else {
        ESP_LOGW(TAG, "could not reach %s (is server.py running, and the firewall open?); clip dropped",
                 AUDIO_TAP_URL);
    }

    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    heap_caps_free(meta);
}

static void tap_task(void *arg)
{
    (void)arg;
    for (;;) {
        tap_clip_t *clip;
        if (xQueueReceive(s_queue, &clip, portMAX_DELAY) == pdTRUE) {
            send_clip(clip);
            clip_free(clip);
        }
    }
}

/* Called on the state machine's task, the only caller of stt_start(). */
static bool tap_init(void)
{
    if (s_queue != NULL) {
        return true;
    }
    s_queue = xQueueCreate(QUEUE_DEPTH, sizeof(tap_clip_t *));
    if (s_queue == NULL) {
        return false;
    }
    /* The stack in PSRAM: internal RAM is the scarce resource on this board,
     * and this task only does socket I/O (no flash, nothing that disables the
     * cache). Core 0, with Wi-Fi and lwIP. */
    const BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(tap_task, "audio_tap", 4096, NULL, 2, NULL, 0,
                                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        vQueueDelete(s_queue);
        s_queue = NULL;
        return false;
    }
    ESP_LOGI(TAG, "tapping clips to %s (variant \"%s\")", AUDIO_TAP_URL, AUDIO_TAP_VARIANT);
    return true;
}

/* One of the clip's two parts is in. The second one queues it for the tap
 * task, from whichever task brought it. */
static void clip_part_done(tap_clip_t *clip)
{
    portENTER_CRITICAL(&s_parts_lock);
    const int left = --clip->parts;
    portEXIT_CRITICAL(&s_parts_lock);
    if (left > 0) {
        return;
    }
    if (clip->wav == NULL || clip->error == NULL || clip->transcript == NULL) {
        clip_free(clip); /* out of memory, said when it happened */
        return;
    }
    if (xQueueSend(s_queue, &clip, 0) != pdTRUE) {
        ESP_LOGW(TAG, "%d clips already waiting to be sent; this one dropped", QUEUE_DEPTH);
        clip_free(clip);
    }
}

/* The result part: what the transcription came to. */
static void clip_result(tap_clip_t *clip, const char *status, const char *error, const char *transcript)
{
    clip->stt_ms     = (esp_timer_get_time() - clip->started_us) / 1000;
    clip->status     = status;
    clip->error      = psram_strdup(error);
    clip->transcript = psram_strdup(transcript);
    if (clip->error == NULL || clip->transcript == NULL) {
        ESP_LOGW(TAG, "out of memory for the transcript; clip dropped");
    }
    clip_part_done(clip);
}

/* The transcription's result is in. */
static void tap_finish(const char *status, const char *error, const char *transcript)
{
    tap_clip_t *clip = atomic_exchange(&s_pending, NULL);
    if (clip != NULL) {
        clip_result(clip, status, error, transcript);
    }
}

/* The copy part: the WAV as it is uploaded, and its levelling, if any. */
static void clip_copy(tap_clip_t *clip, const uint8_t *wav, size_t wav_len)
{
    const int64_t t0 = esp_timer_get_time();
    clip->wav        = heap_caps_malloc(wav_len, MALLOC_CAP_SPIRAM);
    if (clip->wav != NULL) {
        memcpy(clip->wav, wav, wav_len);
        clip->wav_len = wav_len;
        ESP_LOGI(TAG, "copied %u bytes in %u ms", (unsigned)wav_len,
                 (unsigned)((esp_timer_get_time() - t0) / 1000));
    } else {
        ESP_LOGW(TAG, "no PSRAM for a %u byte copy; this clip is not tapped", (unsigned)wav_len);
    }
    clip->level_ms = s_level_ms;
    clip->level    = s_level;
    s_level_ms     = -1;
    /* The raw copy belongs to this clip only if it is the same length. */
    if (s_raw != NULL && s_raw_len == wav_len) {
        clip->raw     = s_raw;
        clip->raw_len = s_raw_len;
    } else {
        heap_caps_free(s_raw);
    }
    s_raw = NULL;
    clip_part_done(clip);
}

/* An upload is starting: a clip waiting for both its parts. */
static tap_clip_t *tap_begin(const app_config_t *config)
{
    if (!tap_init()) {
        ESP_LOGW(TAG, "could not start the tap task");
        return NULL;
    }
    tap_clip_t *clip = heap_caps_calloc(1, sizeof(*clip), MALLOC_CAP_SPIRAM);
    if (clip == NULL) {
        ESP_LOGW(TAG, "no PSRAM for a clip; this one is not tapped");
        return NULL;
    }
    clip->parts    = 2;
    clip->level_ms = -1;
    clip->beep     = beeper_audible();
    snprintf(clip->model, sizeof(clip->model), "%s", config_stt_model(config));
    snprintf(clip->language, sizeof(clip->language), "%s", config->stt_language);
    clip->started_us = esp_timer_get_time();

    /* Still one pending: its transcription has not reported back yet. That
     * happens when an upload is aborted (Wi-Fi lost) and a new dictation
     * starts before the old task has noticed. Send the old audio now rather
     * than lose it. The old task's late "Cancelled" will then be taken as
     * this clip's result: the audio of every clip is always right, but in
     * that one case the result shown next to it is not. */
    tap_clip_t *stale = atomic_exchange(&s_pending, clip);
    if (stale != NULL) {
        clip_result(stale, "unknown", "a newer dictation started before this one's result came back", "");
    }
    return clip;
}

/* ---- the wrapped calls --------------------------------------------------- */

/* Declared from the real functions' own types: if a signature changes in
 * main/, the definitions below stop matching and this fails to compile. */
__typeof__(stt_start) __real_stt_start, __wrap_stt_start;
__typeof__(stt_body_ready) __real_stt_body_ready, __wrap_stt_body_ready;
__typeof__(app_sm_post) __real_app_sm_post, __wrap_app_sm_post;
__typeof__(esp_codec_dev_set_in_gain) __real_esp_codec_dev_set_in_gain, __wrap_esp_codec_dev_set_in_gain;
__typeof__(cleanup_stream_begin) __real_cleanup_stream_begin, __wrap_cleanup_stream_begin;
__typeof__(cleanup_stream_feed) __real_cleanup_stream_feed, __wrap_cleanup_stream_feed;
__typeof__(cleanup_stream_finish) __real_cleanup_stream_finish, __wrap_cleanup_stream_finish;

esp_err_t __wrap_stt_start(const app_config_t *config, const uint8_t *wav, size_t wav_len)
{
    if (s_filling != NULL) {
        /* The last upload was never told to send its clip, which app_sm.c
         * always does: without its audio, that one is dropped. */
        ESP_LOGW(TAG, "the last clip was never released for upload; not tapped");
        clip_part_done(s_filling);
        s_filling = NULL;
    }
    tap_clip_t *clip = (config != NULL && wav != NULL && wav_len > 0) ? tap_begin(config) : NULL;
    const esp_err_t err = __real_stt_start(config, wav, wav_len);
    if (clip != NULL && err != ESP_OK) {
        /* No task was started, so no result event will come, and nothing
         * levels a clip that is not uploaded: copy it as it was recorded,
         * from the blocks (the level stage high-passed the clip itself as it
         * went). Without the PSRAM for that, as it is. */
        tap_finish("not-started", stt_error(), "");
        uint8_t *raw = raw_take(wav, (wav_len - WAV_HEADER_SIZE) / sizeof(int16_t));
        clip_copy(clip, raw != NULL ? raw : wav, wav_len);
        heap_caps_free(raw);
    } else if (clip != NULL) {
        s_filling     = clip;
        s_filling_wav = wav;
        s_filling_len = wav_len;
    }
    return err;
}

void __wrap_stt_body_ready(void)
{
    /* The upload first: the copy only reads the clip, as the upload does,
     * and nothing writes it until the next recording, on this task. */
    __real_stt_body_ready();
    tap_clip_t *clip = s_filling;
    s_filling        = NULL;
    if (clip != NULL) {
        clip_copy(clip, s_filling_wav, s_filling_len);
    }
}

void __wrap_app_sm_post(app_event_t event)
{
    /* Before forwarding: once the state machine has the event it may start
     * the next transcription, which clears the transcript. */
    switch (event) {
    case EV_STT_OK:    tap_finish("ok", "", stt_transcript()); break;
    case EV_STT_EMPTY: tap_finish("empty", "", ""); break;
    case EV_STT_FAIL:  tap_finish("fail", stt_error(), ""); break;
    default:           break;
    }
    __real_app_sm_post(event);
}

int __wrap_esp_codec_dev_set_in_gain(esp_codec_dev_handle_t codec, float db)
{
    s_gain_requested_db = db;
#ifdef AUDIO_TAP_GAIN_DB
    db = AUDIO_TAP_GAIN_DB;
    ESP_LOGW(TAG, "microphone gain: firmware asked for %.1f dB, the tap build sets %.1f dB",
             s_gain_requested_db, db);
#endif
    s_gain_applied_db = db;
    return __real_esp_codec_dev_set_in_gain(codec, db);
}

bool __wrap_cleanup_stream_begin(cleanup_stream_t *st, uint32_t rate, const cleanup_params_t *p, float *scratch,
                                 size_t max_n, float *recent)
{
    /* What the last clip left, if it never got to cleanup_stream_finish()
     * (a tap too short to keep, a cancel, Wi-Fi lost while recording), or to
     * stt_body_ready() (the bench's: stt_bench_start() is not tapped): up to
     * the whole clip's size in blocks, which the next copies need. */
    raw_drop();
    heap_caps_free(s_raw);
    s_raw      = NULL;
    s_level_ms = -1;
    return __real_cleanup_stream_begin(st, rate, p, scratch, max_n, recent);
}

void __wrap_cleanup_stream_feed(cleanup_stream_t *st, int16_t *pcm, size_t k)
{
    /* What the stage will take of them (it stops at max_n, and takes nothing
     * once finished), as they are before it changes them. A block that
     * cannot be had loses this clip's "before"; the clip itself goes on. */
    k = st != NULL && st->ok ? (k < st->max_n - st->fed ? k : st->max_n - st->fed) : 0;
    for (size_t i = 0; i < k && !s_raw_lost;) {
        const size_t b = s_raw_fed / RAW_BLOCK, at = s_raw_fed % RAW_BLOCK;
        if (b >= RAW_BLOCKS ||
            (s_raw_block[b] == NULL &&
             (s_raw_block[b] = heap_caps_malloc(RAW_BLOCK * sizeof(int16_t), MALLOC_CAP_SPIRAM)) == NULL)) {
            s_raw_lost = true;
            break;
        }
        const size_t m = k - i < RAW_BLOCK - at ? k - i : RAW_BLOCK - at;
        memcpy(s_raw_block[b] + at, pcm + i, m * sizeof(int16_t));
        i += m;
        s_raw_fed += m;
    }
    __real_cleanup_stream_feed(st, pcm, k);
}

bool __wrap_cleanup_stream_finish(cleanup_stream_t *st, int16_t *pcm, size_t n, cleanup_report_t *r)
{
    /* Keep the clip as it was, as a WAV of its own: the first n samples fed
     * (a cut took the rest off). Without the PSRAM for it, the page simply
     * has no "before" for this one. The blocks go back to the heap. */
    heap_caps_free(s_raw);
    s_raw     = NULL;
    s_raw_len = WAV_HEADER_SIZE + n * sizeof(int16_t);
    if (st != NULL && st->ok) {
        uint8_t header[WAV_HEADER_SIZE];
        wav_write_header(header, sizeof(header), (uint32_t)(n * sizeof(int16_t)), st->rate, 16, 1);
        s_raw = raw_take(header, n);
    } else {
        raw_drop();
    }
    const int64_t t0 = esp_timer_get_time();
    const bool ok    = __real_cleanup_stream_finish(st, pcm, n, r);
    s_level_ms       = (int)((esp_timer_get_time() - t0) / 1000);
    if (ok && r != NULL) {
        s_level = *r;
    }
    return ok;
}
