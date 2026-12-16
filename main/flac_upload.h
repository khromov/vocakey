/* FLAC for the upload (core/sttfmt.h), by esphome/micro-flac: the same
 * samples in about 58 % of the bytes for speech, which a slow or lossy Wi-Fi
 * link sends in about that share of the time.
 *
 * A C face on the library's C++ encoder, for main/stt_client.c. A stream is
 * its header (flac_upload_begin()) and then each frame in turn
 * (flac_upload_frame()), so the upload is sent as it is encoded: a frame
 * needs only its own samples, and nothing written is changed afterwards.
 *
 * The library writes a header whose sample count is "unknown" until the
 * stream ends, and offers a finished one to write over it afterwards; a
 * stream sent as it is encoded cannot go back. The count is known before the
 * first frame here (the whole clip is recorded), so the header goes out with
 * it: the VocaKey server reads a recording's length from it, for its 120 s
 * limit (web/src/lib/server/stt/flac.ts).
 *
 * The state (the library's encoder object, about 2.1 KB) is the caller's, in
 * PSRAM on the device; encoding allocates nothing, and with these settings
 * takes about 2.8 KB of the calling task's stack (the library says 4.3 KB at
 * most, with everything on). Host-tested: test/host/test_flacup.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FLAC_UPLOAD_HEADER 42      /* "fLaC" and the STREAMINFO block */
#define FLAC_UPLOAD_BLOCK  4096    /* samples in every frame but the last */
#define FLAC_UPLOAD_FRAME_CAP 8212 /* room flac_upload_frame() needs: the library's bound for this format */

/* The library's settings. Measured on the board at 240 MHz (PR #51), and on
 * the owner's 100 dictations levelled as the device levels them:
 *   Rice partitions up to order 6, no LPC: 57.9 % of the WAV, 9 ms per second
 *     of audio, 2.8 KB of stack;
 *   no partitions: 59.5 %, 7.3 ms;
 *   with LPC up to order 8: 55.7 %, 22 ms, 4.0 KB of stack.
 * LPC's 2.2 points cost two and a half times the encoding, on the core and
 * the stack the upload runs on. */
#ifndef FLAC_UPLOAD_RICE_ORDER
#define FLAC_UPLOAD_RICE_ORDER 6
#endif
#ifndef FLAC_UPLOAD_LPC_ORDER
#define FLAC_UPLOAD_LPC_ORDER 0 /* 0: fixed predictors only */
#endif

/* Bytes of state for flac_upload_begin(): any alignment. */
size_t flac_upload_state_size(void);

/* Starts a stream of `total` mono 16-bit samples at `rate` in `state`, and
 * writes its header, FLAC_UPLOAD_HEADER bytes, into `header`. False for a
 * format the library refuses, or fewer than 16 samples. */
bool flac_upload_begin(void *state, uint32_t rate, uint32_t total, uint8_t header[FLAC_UPLOAD_HEADER]);

/* Encodes the next frame. `pcm` is the whole stream's samples (2-byte
 * aligned), the same pointer every call: the frame takes its own from where
 * the last one ended. `out` has `cap` bytes, at least FLAC_UPLOAD_FRAME_CAP,
 * all of which the library may use as scratch. The frame's length; 0 once
 * every sample is encoded, or on an error. */
size_t flac_upload_frame(void *state, const int16_t *pcm, uint8_t *out, size_t cap);

/* The samples not encoded yet. */
uint32_t flac_upload_left(const void *state);

#ifdef __cplusplus
}
#endif
