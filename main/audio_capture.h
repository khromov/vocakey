/* ES8311 microphone capture at 16 kHz / 16-bit / mono.
 *
 * While the screen is lit or dimmed the task reads all the time, so the
 * on-screen level meter is live even when idle — that is what tells us the
 * AXP2101's ALDO1 rail is actually powering the microphone. Recording merely
 * decides whether the samples are also appended to the clip.
 *
 * While the screen is dark nobody sees the meter, and the task, the codec and
 * I2S are off until something needs them (audio_capture_dark()). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "perf_bench.h"
#include "sdkconfig.h"

#define AUDIO_SAMPLE_RATE 16000
#define AUDIO_BITS        16
#define AUDIO_CHANNELS    1
/* The clip is one fixed PSRAM buffer, so there is still a ceiling -- but at
 * 32 KB/s a two-minute cap is 3.84 MB of the 8 MB PSRAM, leaving ~4 MB for
 * everything else, and two minutes of continuous dictation is long enough that
 * it should never be reached in practice. Raising this further is just a bigger
 * malloc, until PSRAM runs out. */
#define AUDIO_MAX_SECONDS 120
#define AUDIO_MAX_PCM_BYTES ((size_t)AUDIO_MAX_SECONDS * AUDIO_SAMPLE_RATE * (AUDIO_BITS / 8) * AUDIO_CHANNELS)

/* A clip shorter than this is an accidental tap, not speech. There is no
 * peak/volume gate: a deliberate hold uploads even if quiet, and true silence
 * returns empty text from the backend rather than being dropped locally. */
#define AUDIO_MIN_CLIP_MS   300

/* The ES8311's ADC scale (REG16), in dB, 0..42 in steps of 6. Until 2026-12
 * every recording was made at 0: the code asked for 42, but opening the
 * speaker's codec handle reset the register straight after (see
 * audio_capture_apply_gain()). At 0, speech sat around -57 dBFS and soft
 * speech needed more than the level stage's +40 dB. 12 dB, compared by ear
 * and measured with scripts/audio-tap (DSP_REPORT.md): the noise floor rises
 * the same 12 dB, so the signal-to-noise ratio is unchanged, the level stage
 * adds 12 dB less, and loud close speech still peaks well below full scale.
 * 42 would clip it. Compare another value with scripts/audio-tap/build.sh
 * --gain. */
#define AUDIO_MIC_GAIN_DB 12

/* Allocates the PSRAM clip, brings up I2S at 16 kHz, opens the codec, and
 * spawns the capture task. Must run after pmic_init(). */
esp_err_t audio_capture_start(void);

/* Sets the microphone gain to AUDIO_MIC_GAIN_DB and logs the register it
 * landed in. audio_capture_start() does it, and app_main() does it again
 * after beeper_init(): the speaker's esp_codec_dev handle is an input too
 * (board.c), so opening it applies that handle's own microphone gain, 0 dB, to
 * the same chip. Whatever the microphone set before is gone after that. */
esp_err_t audio_capture_apply_gain(void);

/* The screen went dark (the panel asleep, ui/ui_power.h), or is dark no
 * longer. From the frame task; returns at once.
 *
 * Dark, with nothing recording and no tone waiting or sounding, the audio
 * path sleeps (board_audio_sleep(): the codec in standby, I2S stopped) and
 * the capture task waits instead of reading every 5 ms. It is woken
 * (board_audio_wake(), about 5 ms, never on the frame task) for whichever
 * comes first: the screen lighting, a recording, or a tone, which wakes it on
 * the beeper task and plays the moment it is up (audio_path_wake()). The
 * decision is core/audiopath.h's.
 *
 * So a BOOT press out of the dark still gets its tone and its recording, both
 * 5 ms later than under a lit screen: the tone gate (core/tonegate.h) starts
 * the clip when the tone that was really played has died away, 112 ms after
 * the press instead of 108, by when the microphone is within 60 counts of
 * its level. With the tones muted there is no tone to wait for, and the clip
 * starts once the ADC has come up, AUDIO_WAKE_SETTLE_MS after it was powered:
 * 33 ms after the press instead of at it. That is out of the quiet; in it the
 * speaker's amplifier has slept too (audio_capture_quiet()), and the tone,
 * and the clip behind it, wait for it to start. */
void audio_capture_dark(bool dark);

/* The board is quiet (sleep_gate.h: Battery saver on, the screen dark, no
 * computer on USB), or is no longer. From the sleep gate; returns at once.
 *
 * In the quiet the speaker's amplifier sleeps with the path, and the path's
 * wake starts it again: a press out of the quiet gets its tone, and its
 * recording its start, as much later as the amplifier takes to start
 * (board.h). Out of it the amplifier stays on in the dark, as it always has.
 * A quiet that begins or ends while the path sleeps switches the amplifier
 * there and then (core/audiopath.h). */
void audio_capture_quiet(bool quiet);

#if !CONFIG_VOCAKEY_ENABLE_HID
/* A bring-up build's `sleep amp 0|1`: the amplifier kept on in the quiet
 * (true), or back to sleeping with the path. For measuring what it costs;
 * nothing is stored, and a restart forgets it. */
void audio_capture_amp_kept(bool kept);
#endif

/* For the beeper task, before it writes a tone: the audio path up, woken here
 * if it was asleep. False if it could not be woken: nothing can play. A tone
 * holds the path up by itself from when it is asked for until it has died
 * away (beeper_quiet()), so the path this returns with is up until the
 * caller's tone has been played or dropped. */
bool audio_path_wake(void);

/* The path is asleep: the capture task is not reading, and is not meant to
 * be (diagnostics.c, which reads this before it reads the task's beats: a
 * wake beats before it says so). Safe from any task. */
bool audio_capture_asleep(void);

/* After a wake, the microphone's first samples are the ADC coming up, clicks
 * of up to a fifth of full scale for 20 ms from when it is powered (measured,
 * board.h). Nothing from before this long after that goes into a clip,
 * however long the wake itself took. What is left then is the level settling,
 * slowly enough for the level stage's 100 Hz high-pass and 50 ms fade-in to
 * take out. */
#define AUDIO_WAKE_SETTLE_MS 30

void audio_record_begin(void); /* reset cursor, start appending */
void audio_record_end(void);   /* stop appending, backfill the WAV header */

/* Keep nothing the microphone takes from at_us on, though the recording goes
 * on until audio_record_end(). For the BOOT button, whose contacts click as
 * they part, before the debounce has seen the release. Safe from any task. */
void audio_record_cut(int64_t at_us);

/* Levels the finished clip for the transcriber (CONFIG_VOCAKEY_AUDIO_LEVEL,
 * core/cleanup.h), in place: the samples only, never the length or the WAV
 * header. Its first pass (the high-pass and the frames) ran as the clip was
 * recorded; this is the rest: the level, the gain, the limiter, the fades,
 * about 3 ms per second of audio (5 beside the Transcribing screen's
 * animation). Only for a clip that is about to be uploaded, which a clip that
 * is dropped (a tap, Wi-Fi lost mid-dictation) should not pay. After
 * audio_record_end(); app_sm.c runs it while the upload connects
 * (stt_body_ready()). Once per recording. */
void audio_clip_level(void);

/* True once a completed clip is long enough and loud enough to be worth
 * uploading. Feeds the sm_guards_t.clip_usable guard. */
bool audio_clip_usable(void);

/* Why the last completed clip was unusable ("Too quiet ...", "Too short ..."),
 * or "" if it was fine. Valid after audio_record_end(), survives discard. */
const char *audio_clip_reject_reason(void);

uint32_t audio_clip_ms(void);
int audio_clip_peak(void);      /* 0..32767 */
size_t audio_clip_pcm_bytes(void);

/* The whole WAV, header included. Valid between audio_record_end() and the
 * next audio_record_begin(). Never freed; the state machine's ordering is
 * what guarantees the network task and the capture task never overlap. */
const uint8_t *audio_clip_wav(size_t *total_len);

void audio_clip_discard(void);

#if PERF_HARNESS
/* For `stt bench` (perf_bench.c), bring-up builds only: makes the clip `n`
 * samples that fill() writes, as audio_record_end() would leave a recording
 * of them, so that the upload path levels and sends them like a dictation:
 * fed to the level stage's first pass as the capture task feeds a recording,
 * timed and logged, so that audio_clip_level() does what a release does.
 * Refused (false) while a recording runs, or past AUDIO_MAX_SECONDS, and
 * given up (false) if a press comes while it loads. On true the bench holds
 * the clip and the level stage until audio_clip_unload(): a recording's
 * start waits for that, so the bench levels it, and starts its upload, before
 * letting go. */
bool audio_clip_load(void (*fill)(int16_t *pcm, size_t n), size_t n);

/* Lets go of the clip after audio_clip_load(). False if a press has been
 * waiting for it: that recording starts now, over the clip, so an upload of
 * it still running is not the clip loaded. */
bool audio_clip_unload(void);
#endif
