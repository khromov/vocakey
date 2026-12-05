/* The measurement harness on the device (test/device/README.md): console
 * commands that time an upload and typing through the real code paths, for
 * the A/B runs of the performance work (PERF_REPORT.md).
 *
 * Bring-up builds only (CONFIG_VOCAKEY_ENABLE_HID=n), where the console takes
 * commands; PERF_HARNESS is 0 in the shipping build, which compiles none of
 * it. The hooks it needs elsewhere (stt_client.h, app_sm.h, audio_capture.h)
 * are behind the same switch. */
#pragma once

#include "sdkconfig.h"

#define PERF_HARNESS (!CONFIG_VOCAKEY_ENABLE_HID)

#ifdef __cplusplus
extern "C" {
#endif

#if PERF_HARNESS
/* `stt bench [RUNS [SECONDS [GAP [DB]]]]`: uploads the canned dictation
 * (test/device/bench_speech.wav, repeated to SECONDS, DB louder) RUNS times,
 * GAP seconds apart, levelled and sent by the code a dictation's release runs
 * (app_sm_bench_upload()). Logs each transcript, the request's timing and the
 * levelled clip's CRC. Never types, never touches Undo or the screen. Runs
 * only while the device is Ready with no upload running. Defaults: 1 run,
 * 5 s, 3 s apart, 0 dB.
 * `stt level [RUNS [SECONDS [DB]]]`: the same clip through the level stage
 * alone, uploaded nowhere: what a recording does as it goes (logged by
 * audio_clip_load()), then what the release does (audio_clip_level()): their
 * times and the CRC. */
void perf_stt_command(const char *args);

/* `kbd type [ascii|intl]`: TYPES A PARAGRAPH INTO THE PAIRED COMPUTER, through
 * hid_kbd_type() like a transcript, and logs the time per character. Only
 * with a scratch editor focused on that computer. Refused unless the device
 * is Ready with no dictation waiting for Send or Undo. */
void perf_kbd_command(const char *args);
#endif

#ifdef __cplusplus
}
#endif
