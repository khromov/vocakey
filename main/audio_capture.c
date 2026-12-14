#include "audio_capture.h"

#include <math.h>
#include <string.h>

#include "app_sm.h"
#include "board.h"
#include "core/audiopath.h"
#include "core/cleanup.h"
#include "core/tonegate.h"
#include "core/wav.h"
#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "beeper.h"
#include "diagnostics.h"
#include "ui.h"

static const char *TAG = "audio";

/* board.c runs the I2S pair at one fixed rate; the WAV header and the clip
 * arithmetic below assume it is this one. */
_Static_assert(AUDIO_SAMPLE_RATE == BOARD_AUDIO_SAMPLE_RATE,
               "audio_capture.h and board.h disagree on the sample rate");

/* One I2S DMA buffer per read, 5 ms: board_mic_read() times each one. */
#define CHUNK_SAMPLES BOARD_AUDIO_DMA_FRAMES
#define SAMPLE_NS     (1000000000u / AUDIO_SAMPLE_RATE)

/* Peak that fills the level meter: what 8000 was at 0 dB of gain, raised by
 * AUDIO_MIC_GAIN_DB with it, so the bars move as they always have. Speech peaks
 * at about 500-3000 at 0 dB; against this (and the square root below) it spans
 * the bars instead of pinning them near zero. */
static float s_meter_ref; /* 8000 * 10^(AUDIO_MIC_GAIN_DB / 20), set in audio_capture_start() */

static esp_codec_dev_handle_t s_mic;
static uint8_t *s_clip;      /* [WAV_HEADER_SIZE][pcm...] in PSRAM */
static size_t s_cursor;      /* pcm bytes written */
static volatile bool s_recording;
/* When the recording began, and when the BOOT button's release cut it off
 * (audio_record_cut()). Set from the state machine's and the button's tasks,
 * read by the capture task, and 64-bit, so under a lock. */
static portMUX_TYPE s_gate_lock = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_open_us, s_close_us;
/* When the clip's first sample was taken, for the log, and its latest, so a
 * cut that reaches into the past (audio_record_cut()) can come off the end. */
static int64_t s_first_us, s_last_us;
static uint32_t s_clip_ms;
static int s_clip_peak;
static int s_live_peak;
static const char *s_reject; /* why the last clip was unusable, or "" */

static int16_t s_chunk[CHUNK_SAMPLES];
static int16_t s_kept[CHUNK_SAMPLES];

#if CONFIG_VOCAKEY_AUDIO_LEVEL
/* The level stage (core/cleanup.h) as the clip is recorded: the capture task
 * high-passes each chunk it keeps and measures its frames, the release does
 * the rest (audio_clip_level()). Its state is ~100 bytes here; its scratch,
 * the frames' levels for the longest clip (48 KB) and the last
 * CLEANUP_RECENT samples' peaks (8 KB), is PSRAM. */
#define MAX_SAMPLES (AUDIO_MAX_PCM_BYTES / sizeof(int16_t))
static cleanup_stream_t s_level;
static float *s_scratch;

static void level_begin(void)
{
    const size_t frames = cleanup_frames(MAX_SAMPLES, AUDIO_SAMPLE_RATE);
    (void)cleanup_stream_begin(&s_level, AUDIO_SAMPLE_RATE, &CLEANUP_DEFAULTS, s_scratch, MAX_SAMPLES,
                               s_scratch + 2 * frames);
}
#endif

/* The audio path's power (audio_capture_dark()).
 *
 * What to do with it is core/audiopath.h's answer; this is the doing.
 * s_path_lock is held by whoever puts the path to sleep or wakes it, for as
 * long as that takes and no longer: the capture task, and the beeper task for
 * a tone that finds it asleep. Reading and playing take no lock:
 *   - only the capture task puts the path to sleep, and never in the middle
 *     of a read;
 *   - a tone holds the path up by itself from when it is asked for until it
 *     has died away (beeper_quiet() is what the sleep goes by, looked at
 *     under the lock), so the beeper writes without the lock too. */
static TaskHandle_t s_task;
static SemaphoreHandle_t s_path_lock;
/* Written under s_path_lock, read without it by the capture task before
 * every read and by diagnostics.c on the other core: with the atomics. */
static bool s_path_up = true;
static volatile bool s_dark;
static volatile bool s_quiet;    /* audio_capture_quiet(): the amplifier may sleep with the path */
static volatile bool s_amp_kept; /* a bring-up build's `sleep amp 0`: it may not, quiet or not */
static volatile int s_woke_us = -1; /* what the last wake took, until the capture task has logged it */
/* A sleep that could not start (the codec did not answer) is not tried again
 * before this: the capture task would otherwise try at every read. Its own. */
static int64_t s_sleep_after_us;
#define SLEEP_RETRY_US 1000000
#define WAKE_RETRY_MS  200

static bool path_up(void) { return __atomic_load_n(&s_path_up, __ATOMIC_SEQ_CST); }

/* What is wanted of the path now. The beeper's lock is taken only where the
 * answer hangs on it: lit, or recording, the path is wanted whatever the
 * tones do. */
static audiopath_want_t path_want(void)
{
    audiopath_want_t w = {.dark = s_dark, .recording = s_recording, .tone = false, .quiet = s_quiet && !s_amp_kept};
    w.tone = w.dark && !w.recording && !beeper_quiet();
    return w;
}

/* Under s_path_lock. True with the path up. */
static bool path_wake(void)
{
    if (path_up()) {
        return true;
    }
    const int64_t t0 = esp_timer_get_time();
    if (board_audio_wake() != ESP_OK) {
        return false; /* asleep still, nothing running; board.c has said why */
    }
    s_woke_us = (int)(esp_timer_get_time() - t0);
    /* The beat before the word that it is up: whoever then finds it up finds
     * the beat as well, and five seconds that end in a wake are not a dead
     * microphone (diagnostics.c). */
    diag_beat_audio();
    __atomic_store_n(&s_path_up, true, __ATOMIC_SEQ_CST);
    return true;
}

/* The capture task, before every read. True: the path is up, read. False: it
 * is asleep, and the task has waited here until something may want it. */
static bool path_ready(void)
{
    audiopath_want_t want = path_want();
    audiopath_do_t todo   = audiopath_next(path_up(), board_amp_on(), &want);
    if (todo == AUDIOPATH_READ ||
        (todo == AUDIOPATH_SLEEP && esp_timer_get_time() < s_sleep_after_us)) {
        return true; /* lit or dimmed: two flags */
    }
    /* Under the lock, and asked again: a tone asked for meanwhile holds the
     * path up, and the beeper task may have just woken it. */
    xSemaphoreTake(s_path_lock, portMAX_DELAY);
    want = path_want();
    todo = audiopath_next(path_up(), board_amp_on(), &want);
    const bool amp_off = audiopath_amp_off(&want);
    bool done = true;
    if (todo == AUDIOPATH_SLEEP) {
        done = board_audio_sleep(amp_off) == ESP_OK;
        if (done) {
            __atomic_store_n(&s_path_up, false, __ATOMIC_SEQ_CST);
            s_live_peak = 0;
            ui_set_level(0);
            ESP_LOGD(TAG, "the screen is dark: codec and I2S off, the amplifier %s", amp_off ? "off" : "on");
        }
    } else if (todo == AUDIOPATH_WAKE) {
        done = path_wake();
    } else if (todo == AUDIOPATH_AMP) {
        (void)board_audio_amp(!amp_off); /* asleep, under the lock: it cannot fail */
        ESP_LOGD(TAG, "the amplifier %s in the dark", amp_off ? "off" : "on");
    }
    xSemaphoreGive(s_path_lock);

    switch (todo) {
    case AUDIOPATH_READ:
        break;
    case AUDIOPATH_SLEEP:
        if (done) {
            return false; /* asleep: the next look waits, or wakes it for what has come meanwhile */
        }
        s_sleep_after_us = esp_timer_get_time() + SLEEP_RETRY_US; /* still up: read on, and again later */
        break;
    case AUDIOPATH_WAKE:
        if (!done) {
            vTaskDelay(pdMS_TO_TICKS(WAKE_RETRY_MS)); /* the codec did not answer: again shortly, if still wanted */
            return false;
        }
        break;
    case AUDIOPATH_AMP:
        return false; /* and the next look waits */
    case AUDIOPATH_WAIT:
        /* audio_capture_dark(false), audio_capture_quiet(), audio_record_begin() or a tone's audio_path_wake() */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        return false;
    }
    /* Said here, not where it happened: a tone was waiting for that. */
    const int woke_us = s_woke_us;
    if (woke_us >= 0) {
        s_woke_us = -1;
        ESP_LOGD(TAG, "codec and I2S back on in %d.%d ms", woke_us / 1000, woke_us % 1000 / 100);
    }
    return true;
}

void audio_capture_dark(bool dark)
{
    s_dark = dark;
    /* Lit: the capture task is waiting for this. Dark: it sees the flag at
     * its next read, 5 ms on at most. */
    if (!dark && s_task != NULL) {
        xTaskNotifyGive(s_task);
    }
}

void audio_capture_quiet(bool quiet)
{
    s_quiet = quiet;
    if (s_task != NULL) {
        xTaskNotifyGive(s_task); /* asleep, it waits: the amplifier follows at once */
    }
}

#if !CONFIG_VOCAKEY_ENABLE_HID
void audio_capture_amp_kept(bool kept)
{
    s_amp_kept = kept;
    if (s_task != NULL) {
        xTaskNotifyGive(s_task);
    }
}
#endif

bool audio_path_wake(void)
{
    if (s_path_lock == NULL) {
        return true; /* the recorder never started: nothing puts the path to sleep */
    }
    /* The lock even to look: the path may be on its way to sleep this moment
     * (it was not wanted when the capture task last asked), and is then
     * woken again behind that. */
    xSemaphoreTake(s_path_lock, portMAX_DELAY);
    const bool was_up = path_up();
    const bool up     = path_wake();
    xSemaphoreGive(s_path_lock);
    if (up && !was_up && s_task != NULL) {
        xTaskNotifyGive(s_task); /* the capture task reads again while the path is up */
    }
    return up;
}

bool audio_capture_asleep(void) { return !path_up(); }

static int peak_of(const int16_t *s, size_t n)
{
    int peak = 0;
    for (size_t i = 0; i < n; i++) {
        /* -32768 negates to itself in int16; widen before abs. */
        const int v = s[i] < 0 ? -(int)s[i] : (int)s[i];
        if (v > peak) {
            peak = v;
        }
    }
    return peak;
}

static void capture_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!path_ready()) {
            continue;
        }
        int64_t last_us;
        if (board_mic_read(s_chunk, &last_us) != 0) {
            ESP_LOGW(TAG, "codec read failed");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        diag_beat_audio();

        const int peak = peak_of(s_chunk, CHUNK_SAMPLES);

        /* Decay the meter so it falls smoothly rather than flickering: by 1/32
         * a chunk, which over 20 ms is the 1/8 it always fell by. Multiplied
         * first, so it still reaches 0 from below 32. */
        s_live_peak = peak > s_live_peak ? peak : (s_live_peak * 31) / 32;

        /* Map the peak to a 0..100 meter. NOT against full scale (32767): speech
         * peaks around 500-3000, so that mapping pinned every bar near the floor
         * and the meter looked like a flat line. Reference a realistic loud-speech
         * level instead, and take the square root so quiet speech still lifts the
         * bars visibly rather than hugging zero. */
        float norm = (float)s_live_peak / s_meter_ref;
        if (norm > 1.0f) {
            norm = 1.0f;
        }
        ui_set_level((int)(sqrtf(norm) * 100.0f));

        if (s_recording) {
            /* Keep our own tones out. They play from a speaker two centimetres
             * from this microphone, and a 1320 Hz sine in a clip is something a
             * transcriber will happily try to turn into a word. The press tone
             * was asked for just before the recording began and the clip starts
             * the moment it has died away; the release tone is asked for just
             * before it ends, and nothing from then on is kept. By time, not by
             * listening for it: see core/tonegate.h. Before measuring the clip
             * peak, or our own beep would set it. */
            tonegate_t gate;
            portENTER_CRITICAL(&s_gate_lock);
            gate.open_us  = s_open_us;
            gate.close_us = s_close_us;
            portEXIT_CRITICAL(&s_gate_lock);
            beeper_window(&gate.mute_from_us, &gate.mute_until_us);
            /* Out of the dark, the path was woken for this recording: not
             * the ADC coming up (the header). Under a tone's window, which
             * ends long after it, this changes nothing. */
            gate.open_us = audiopath_keep_from_us(gate.open_us, board_adc_on_us(), AUDIO_WAKE_SETTLE_MS * 1000);
            int64_t last_kept_us;
            const size_t kept = tonegate_keep(&gate, s_chunk, CHUNK_SAMPLES, last_us, SAMPLE_NS,
                                              s_kept, &last_kept_us);
            if (kept == 0) {
                continue;
            }
            if (s_cursor == 0) {
                /* When the clip's first sample was taken: kept samples are
                 * contiguous within a chunk unless a window cut its middle,
                 * which a clip's first chunk does not have. */
                s_first_us = last_kept_us - (int64_t)(kept - 1) * SAMPLE_NS / 1000;
            }

            const int kept_peak = peak_of(s_kept, kept);
            if (kept_peak > s_clip_peak) {
                s_clip_peak = kept_peak;
            }

            const size_t bytes = kept * sizeof(int16_t);
            const size_t room  = AUDIO_MAX_PCM_BYTES - s_cursor;
            const size_t n     = room < bytes ? room : bytes;
#if CONFIG_VOCAKEY_AUDIO_LEVEL
            /* High-passed in place here, in internal RAM, as it goes into
             * the clip: the release then has only the level to work out and
             * the gain to apply. Exactly what levelling the whole clip at the
             * release did, cut or not (core/cleanup.h). */
            cleanup_stream_feed(&s_level, s_kept, n / sizeof(int16_t));
#endif
            memcpy(s_clip + WAV_HEADER_SIZE + s_cursor, s_kept, n);
            /* With the cut's arithmetic (kept_bytes()) reading both on another
             * task: 64-bit, so a torn read is possible without the lock. */
            portENTER_CRITICAL(&s_gate_lock);
            s_cursor += n;
            s_last_us = last_kept_us;
            portEXIT_CRITICAL(&s_gate_lock);

            s_clip_ms = (uint32_t)(s_cursor / (AUDIO_SAMPLE_RATE * sizeof(int16_t) / 1000));
            ui_set_clip(s_clip_ms, s_clip_peak);

            if (s_cursor >= AUDIO_MAX_PCM_BYTES) {
                /* Stop appending here rather than waiting for the state
                 * machine to react, so the tail of the clip is never a
                 * partially overwritten buffer. */
                s_recording = false;
                app_sm_post(EV_REC_MAX);
            }
        }
    }
}

esp_err_t audio_capture_start(void)
{
    s_meter_ref = 8000.0f * powf(10.0f, AUDIO_MIC_GAIN_DB / 20.0f);
    s_clip = heap_caps_malloc(WAV_HEADER_SIZE + AUDIO_MAX_PCM_BYTES, MALLOC_CAP_SPIRAM);
#if CONFIG_VOCAKEY_AUDIO_LEVEL
    s_scratch = heap_caps_malloc(
        (2 * cleanup_frames(MAX_SAMPLES, AUDIO_SAMPLE_RATE) + CLEANUP_RECENT) * sizeof(float), MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_scratch != NULL, ESP_ERR_NO_MEM, TAG, "no PSRAM for the clean-up");
#endif
    ESP_RETURN_ON_FALSE(s_clip != NULL, ESP_ERR_NO_MEM, TAG, "no PSRAM for %u byte clip",
                        (unsigned)(WAV_HEADER_SIZE + AUDIO_MAX_PCM_BYTES));

    /* I2S at 16 kHz/16-bit/mono, then the ES8311 as a microphone. Each step
     * logs its own failure in detail. */
    ESP_RETURN_ON_ERROR(board_audio_init(), TAG, "I2S");
    s_mic = board_codec_microphone();
    ESP_RETURN_ON_FALSE(s_mic != NULL, ESP_FAIL, TAG, "microphone init failed");

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = AUDIO_BITS,
        .channel         = AUDIO_CHANNELS,
        .channel_mask    = 0,
        .sample_rate     = AUDIO_SAMPLE_RATE,
    };
    ESP_RETURN_ON_FALSE(esp_codec_dev_open(s_mic, &fs) == 0, ESP_FAIL, TAG, "codec open");
    ESP_RETURN_ON_ERROR(audio_capture_apply_gain(), TAG, "set gain");

    s_path_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_path_lock != NULL, ESP_ERR_NO_MEM, TAG, "no memory for the path's lock");

    /* Core 1: I2S DMA has hard deadlines and core 0 carries Wi-Fi. */
    BaseType_t ok = xTaskCreatePinnedToCore(capture_task, "audio_cap", 4096, NULL, 6, &s_task, 1);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_FAIL, TAG, "task create");

    ESP_LOGI(TAG, "capture up: %d Hz, %d-bit, mono, clip cap %u s", AUDIO_SAMPLE_RATE, AUDIO_BITS,
             AUDIO_MAX_SECONDS);
    return ESP_OK;
}

esp_err_t audio_capture_apply_gain(void)
{
    ESP_RETURN_ON_FALSE(s_mic != NULL, ESP_ERR_INVALID_STATE, TAG, "microphone not open");
    ESP_RETURN_ON_FALSE(esp_codec_dev_set_in_gain(s_mic, AUDIO_MIC_GAIN_DB) == 0, ESP_FAIL, TAG,
                        "set gain");
    /* Read back: the ES8311 has one ADC scale register for both handles on
     * it, and opening the speaker's handle writes it too (see the header). */
    int reg = -1;
    esp_codec_dev_read_reg(s_mic, 0x16, &reg);
    ESP_LOGI(TAG, "microphone gain %d dB (ES8311 REG16 = 0x%02X)", AUDIO_MIC_GAIN_DB, reg & 0xFF);
    return ESP_OK;
}

void audio_record_cut(int64_t at_us)
{
    portENTER_CRITICAL(&s_gate_lock);
    if (at_us < s_close_us) {
        s_close_us = at_us;
    }
    portEXIT_CRITICAL(&s_gate_lock);
}

#if PERF_HARNESS
/* The bench's hold on the clip, from audio_clip_load() to
 * audio_clip_unload(), and a recording's start exclude each other: both
 * write s_clip, s_cursor and the level stage, and the bench's task runs at
 * the state machine's priority on its core, so the two would take turns. A
 * press that comes while the bench holds the clip waits: while the bench
 * loads it, until its next chunk, where it gives up; while it levels it,
 * until that is done. Under s_gate_lock. Bring-up builds only. */
static bool s_bench_holds;
static volatile bool s_press_waiting; /* from a press's start until s_recording is set */
#endif

void audio_record_begin(void)
{
#if PERF_HARNESS
    for (;;) {
        portENTER_CRITICAL(&s_gate_lock);
        s_press_waiting = true;
        const bool held = s_bench_holds;
        portEXIT_CRITICAL(&s_gate_lock);
        if (!held) {
            break;
        }
        vTaskDelay(1);
    }
#endif
    s_cursor    = 0;
    s_clip_ms   = 0;
    s_clip_peak = 0;
    s_first_us  = 0;
    s_last_us   = 0;
    /* The screen's copy too, now: the next report from the capture task is
     * only after the press tone, and until then it would show the last
     * clip's length. */
    ui_set_clip(0, 0);
#if CONFIG_VOCAKEY_AUDIO_LEVEL
    level_begin(); /* before the capture task appends: it does so only once s_recording is set */
#endif
    portENTER_CRITICAL(&s_gate_lock);
    s_open_us  = esp_timer_get_time();
    s_close_us = TONEGATE_NEVER;
    portEXIT_CRITICAL(&s_gate_lock);
    s_recording = true;
    if (s_task != NULL) {
        xTaskNotifyGive(s_task); /* the path may be asleep (the screen dark): awake for this */
    }
#if PERF_HARNESS
    portENTER_CRITICAL(&s_gate_lock);
    s_press_waiting = false;
    portEXIT_CRITICAL(&s_gate_lock);
#endif
    ESP_LOGI(TAG, "record: begin");
}

/* The clip's length once a cut is applied. A cut reaches back past what the
 * capture task has already kept (the BOOT button's click comes before its
 * release is seen), so what was taken from the cut on comes off the end. The
 * tail of a clip is one unbroken run of samples: no tone plays while someone
 * talks. Read on the state machine's task while the capture task may still
 * be appending, so the three values are read together, under the lock. */
static size_t kept_bytes(void)
{
    portENTER_CRITICAL(&s_gate_lock);
    const int64_t close_us = s_close_us;
    const int64_t last_us  = s_last_us;
    const size_t cursor    = s_cursor;
    portEXIT_CRITICAL(&s_gate_lock);
    if (cursor == 0 || close_us > last_us) {
        return cursor;
    }
    const size_t drop =
        ((size_t)((last_us - close_us) * AUDIO_SAMPLE_RATE / 1000000) + 1) * sizeof(int16_t);
    return drop < cursor ? cursor - drop : 0;
}

static uint32_t ms_of(size_t bytes)
{
    return (uint32_t)(bytes / (AUDIO_SAMPLE_RATE * sizeof(int16_t) / 1000));
}

void audio_record_end(void)
{
    s_recording = false;
    s_cursor    = kept_bytes();
    s_clip_ms   = ms_of(s_cursor);
    /* Applied: a later kept_bytes() must not take it off a second time. */
    portENTER_CRITICAL(&s_gate_lock);
    s_close_us = TONEGATE_NEVER;
    portEXIT_CRITICAL(&s_gate_lock);
    /* Backfill the header now that the payload length is known. The PCM was
     * written straight into s_clip + 44, so no copy is needed. */
    wav_write_header(s_clip, WAV_HEADER_SIZE, (uint32_t)s_cursor, AUDIO_SAMPLE_RATE, AUDIO_BITS,
                     AUDIO_CHANNELS);
    /* Only a too-short tap is rejected now. A quiet clip still uploads: if the
     * user held the button and spoke, that intent is honoured, and true silence
     * comes back as empty text ("No speech detected") rather than being eaten
     * here. A client-side volume gate that discards a deliberate hold is wrong. */
    s_reject = s_clip_ms < AUDIO_MIN_CLIP_MS ? "Too short - hold and speak" : "";
    /* How long the press tone held the start back. */
    ESP_LOGI(TAG, "record: end -- %u ms, %u bytes, peak %d/32767 (%s); starts %d ms after the press",
             (unsigned)s_clip_ms, (unsigned)s_cursor, s_clip_peak, s_reject[0] ? s_reject : "usable",
             s_cursor ? (int)((s_first_us - s_open_us) / 1000) : -1);
}

void audio_clip_level(void)
{
#if CONFIG_VOCAKEY_AUDIO_LEVEL
    /* In place, before anything reads the samples: the upload, which
     * connects meanwhile, reads them only after stt_body_ready(), and that is
     * where the listening-test tap copies them too. The length and the
     * header stay as they are. The samples were high-passed as they were
     * recorded; the cut, if any, took the end off since. */
    const int64_t t0 = esp_timer_get_time();
    cleanup_report_t r;
    if (s_cursor > 0 && cleanup_stream_finish(&s_level, (int16_t *)(s_clip + WAV_HEADER_SIZE),
                                              s_cursor / sizeof(int16_t), &r)) {
        ESP_LOGI(TAG, "levelled in %d ms: speech %.1f dBFS, floor %.1f dBFS, %+.1f dB%s; limiter on %u samples, at most %.1f dB",
                 (int)((esp_timer_get_time() - t0) / 1000), r.speech_dbfs, r.noise_dbfs, r.gain_db,
                 r.speech ? "" : " (no speech found)", (unsigned)r.limited, r.max_reduction_db);
    }
#endif
}

bool audio_clip_usable(void)
{
    /* Asked by the state machine for the release itself, before
     * audio_record_end() has trimmed the clip: judge it as it will be. */
    return ms_of(kept_bytes()) >= AUDIO_MIN_CLIP_MS;
}

const char *audio_clip_reject_reason(void) { return s_reject; }

uint32_t audio_clip_ms(void) { return s_clip_ms; }
int audio_clip_peak(void) { return s_clip_peak; }
size_t audio_clip_pcm_bytes(void) { return s_cursor; }

const uint8_t *audio_clip_wav(size_t *total_len)
{
    if (total_len != NULL) {
        *total_len = WAV_HEADER_SIZE + s_cursor;
    }
    return s_clip;
}

void audio_clip_discard(void)
{
    s_recording = false;
    s_cursor    = 0;
    s_clip_ms   = 0;
    s_clip_peak = 0;
}

#if PERF_HARNESS
bool audio_clip_load(void (*fill)(int16_t *pcm, size_t n), size_t n)
{
    if (s_clip == NULL || n * sizeof(int16_t) > AUDIO_MAX_PCM_BYTES) {
        return false;
    }
    portENTER_CRITICAL(&s_gate_lock);
    const bool ok = !s_recording && !s_press_waiting;
    s_bench_holds = ok;
    portEXIT_CRITICAL(&s_gate_lock);
    if (!ok) {
        return false;
    }
    int16_t *pcm = (int16_t *)(s_clip + WAV_HEADER_SIZE);
    fill(pcm, n);
#if CONFIG_VOCAKEY_AUDIO_LEVEL
    /* Fed to the level stage as the capture task feeds a recording, chunk by
     * chunk, so that audio_clip_level() then does what a release does. Here
     * all at once, timed: a recording spreads it over its length. */
    const int64_t t0 = esp_timer_get_time();
    level_begin();
    for (size_t i = 0; i < n; i += CHUNK_SAMPLES) {
        if (s_press_waiting) {
            ESP_LOGW(TAG, "bench clip given up: a recording is starting");
            (void)audio_clip_unload();
            return false;
        }
        cleanup_stream_feed(&s_level, pcm + i, n - i < CHUNK_SAMPLES ? n - i : CHUNK_SAMPLES);
    }
    ESP_LOGI(TAG, "bench clip high-passed and measured in %d ms (a recording does this as it goes)",
             (int)((esp_timer_get_time() - t0) / 1000));
#endif
    s_cursor    = n * sizeof(int16_t);
    s_clip_ms   = ms_of(s_cursor);
    s_clip_peak = peak_of(pcm, n);
    s_reject    = "";
    wav_write_header(s_clip, WAV_HEADER_SIZE, (uint32_t)s_cursor, AUDIO_SAMPLE_RATE, AUDIO_BITS,
                     AUDIO_CHANNELS);
    return true;
}

bool audio_clip_unload(void)
{
    portENTER_CRITICAL(&s_gate_lock);
    const bool alone = !s_press_waiting;
    s_bench_holds    = false;
    portEXIT_CRITICAL(&s_gate_lock);
    return alone;
}
#endif
