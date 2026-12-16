/* Speech-to-text over HTTP(S).
 *
 * OpenAI-compatible /v1/audio/transcriptions endpoints reject a raw audio
 * body: the WAV has to be one part of a multipart/form-data form. The framing and the exact
 * Content-Length come from core/multipart.c, so the ~1 MB of audio streams
 * straight out of PSRAM and is never copied.
 *
 * response_format=json, the one format every OpenAI transcription model
 * accepts; core/sttresp.c takes the "text" member out of the answer, and a
 * server that answers with the plain transcript anyway is taken as is. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "audio_capture.h"
#include "config_store.h"
#include "core/sm.h"
#include "perf_bench.h"

/* Transcript buffer size, NUL included. Sized for the longest clip the
 * recorder can produce: fast English is ~3 words/s at ~7 bytes/word, so
 * AUDIO_MAX_SECONDS of speech is ~2.5 KB of text; 32 B/s leaves headroom for
 * wordier languages and multibyte UTF-8. hid_kbd sizes its copy buffer from
 * this, so the two can never disagree. */
#define STT_TRANSCRIPT_CAP (AUDIO_MAX_SECONDS * 32)

/* Uploads `wav` on a background task and posts EV_STT_OK, EV_STT_EMPTY (the
 * clip was silence) or EV_STT_FAIL. HTTP, and HTTPS that accepts any
 * certificate, are intended only for a trusted local network. Refused, with
 * a reason in stt_error(), while an earlier request is still running: one
 * whose dictation was given up on can outlive it by up to its timeout.
 *
 * The request connects and sends its headers at once, but reads `wav` only
 * after stt_body_ready(): until then the caller may still change the samples
 * (it levels them meanwhile), though never the length or the header. */
esp_err_t stt_start(const app_config_t *config, const uint8_t *wav, size_t wav_len);

/* The clip handed to stt_start() is final: the request may send it. Call it
 * once after every stt_start() that returned ESP_OK, on every path; a
 * request that ended before it (a failed connection, say) simply never reads
 * the clip. */
void stt_body_ready(void);

/* Asks the in-flight request to give up. */
void stt_abort(void);

/* Valid after EV_STT_OK. Normalised, NUL-terminated. */
const char *stt_transcript(void);

/* A short, human-readable reason after EV_STT_FAIL. Never contains the key.
 * Empty again after stt_clear_error(), and when the next upload starts. */
const char *stt_error(void);

/* The reason has been shown: forget it, so that a later error that has
 * nothing to do with an upload does not show it again. */
void stt_clear_error(void);

#if PERF_HARNESS
/* For `stt bench` (perf_bench.c), bring-up builds only: stt_start() for the
 * bench, whose outcome goes to stt_bench_result() and never to the state
 * machine, so nothing is typed and nothing reaches the screen. One call, so
 * that a dictation's own stt_start() can never be taken for the bench's. */
esp_err_t stt_bench_start(const app_config_t *config, const uint8_t *wav, size_t wav_len);

/* A request is running: stt_start() would refuse another. */
bool stt_busy(void);

/* What the bench's request came to: EV_STT_OK (stt_transcript()),
 * EV_STT_EMPTY or EV_STT_FAIL (stt_error()); EV_NONE while it runs. */
app_event_t stt_bench_result(void);

/* `stt format wav`: the bench's uploads go as WAV wherever they go, to be
 * compared with FLAC (core/sttfmt.h) on one build; `stt format auto` undoes
 * it. Dictations are never touched. */
void stt_bench_force_wav(bool on);
#endif
