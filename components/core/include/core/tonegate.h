/* Keeping the device's own tones out of its recordings.
 *
 * The confirmation tones play through a speaker two centimetres from the
 * microphone, and a transcriber hears a 1320 Hz beep as a word. So a clip
 * holds only what the microphone took after the press tone had died away,
 * and nothing it took while a later tone (the release tone) was sounding.
 *
 * Both are decided by time, on one microsecond clock (esp_timer on the
 * device). The beeper knows when a tone was asked for and when its samples
 * went to I2S; the I2S driver says when each buffer of microphone samples was
 * finished (miclock below). Nothing here listens for the tone, so a word
 * spoken over it cannot confuse it.
 *
 * Pure, so the arithmetic has a host test (test/host/test_tonegate.c). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TONEGATE_NEVER INT64_MAX

/* When the speaker is sounding. A tone asked for while the window is still
 * open (a press right after a release) joins it rather than starting a new
 * one. Zeroed, there has never been a tone. */
typedef struct {
    int64_t from_us;    /* the window's first tone was asked for: it cannot sound earlier */
    int64_t until_us;   /* its last tone has died away; TONEGATE_NEVER while one is still waiting */
    int64_t tx_free_us; /* everything handed to I2S so far has played out */
    int64_t end_us;     /* the latest played tone, ringing included, has died away */
    int waiting;        /* tones asked for and neither played nor dropped yet */
} tonegate_window_t;

/* A tone was asked for at now_us. */
void tonegate_asked(tonegate_window_t *w, int64_t now_us);

/* A tone's samples were handed to I2S at write_us. It starts after whatever
 * went before it has played, or, with I2S idle, within one DMA buffer of
 * write_us: the driver fills the buffer after the one being played. It lasts
 * tone_us, and ring_us more covers the codec's filters, the speaker ringing
 * down and the room. */
void tonegate_played(tonegate_window_t *w, int64_t write_us, int64_t tone_us, int64_t buffer_us,
                     int64_t ring_us);

/* A tone that was asked for will not play after all (muted while it waited). */
void tonegate_dropped(tonegate_window_t *w);

/* Nothing sounds at now_us and nothing is about to: no tone is waiting to
 * play, and the last one played has died away. What the audio path's power
 * goes by: while the screen is dark the codec and I2S are switched off, but
 * never under a tone (audio_capture.c). */
bool tonegate_silent(const tonegate_window_t *w, int64_t now_us);

/* Which samples a recording keeps: those taken at or after open_us, before
 * close_us, and outside [mute_from_us, mute_until_us). */
typedef struct {
    int64_t open_us;  /* the recording began */
    int64_t close_us; /* nothing from here on (the BOOT button's click); TONEGATE_NEVER: no end yet */
    int64_t mute_from_us;
    int64_t mute_until_us;
} tonegate_t;

/* `in` holds n samples, the last taken at last_us and the others period_ns
 * apart before it. Copies the ones the gate keeps to `out`, in order (out may
 * be in), and returns how many. If any were kept and last_kept_us is not NULL,
 * it gets when the last of them was taken. */
size_t tonegate_keep(const tonegate_t *g, const int16_t *in, size_t n, int64_t last_us,
                     uint32_t period_ns, int16_t *out, int64_t *last_kept_us);

/* Which microphone DMA buffer a read returned, so its samples can be timed.
 *
 * The I2S driver queues finished buffers and every read takes the oldest, one
 * whole buffer per read. Counting reads therefore names the buffer, and the
 * driver's callback, which numbers buffers as they finish, says when it
 * finished. Counting alone can drift: a read made while the driver is being
 * reconfigured returns silence without taking a buffer, and enabling a channel
 * empties its queue. Two facts correct it:
 *   - a read cannot return a buffer that has not finished yet (every read);
 *   - a read that had to wait got the first buffer to finish after it began
 *     (once MICLOCK_RESYNC reads in a row say so: a reader held up mid-read
 *     with a backlog also looks as if it waited, but only for a read or two).
 * In steady use the reader keeps up and waits on every read, so it is exact.
 *
 * A channel that is stopped for a while and started again (the audio path
 * sleeps while the screen is dark) throws away what it had queued, and its
 * reader had stopped before it. Counting on from the read before the stop
 * would name buffers from before it for the reads it takes to resync, and
 * starting from nothing would take the first read for the newest buffer, when
 * a reader that comes late to the started channel gets the oldest one waiting:
 * timed later than it was taken, which is the wrong way round for a clip's
 * start, where what was taken before the gate opened must stay out. So the
 * start itself is told (miclock_restart()), and every read after it is
 * counted off from there, exactly. */
#define MICLOCK_RESYNC 3

typedef struct {
    uint32_t last;     /* the buffer the previous read returned */
    uint32_t dropped;  /* the driver's overflow count at that read */
    uint8_t disagree;  /* waited reads in a row the count disagreed with */
    bool started;
} miclock_t;

/* done_before and done_after: buffers the driver had finished when the read
 * began and when it returned (done_after >= 1). dropped: how many it has
 * thrown away unread because the reader fell behind. waited: the read blocked
 * for a buffer. Returns the number of the buffer this read returned, counting
 * from 0 in the same numbering as done_*. */
uint32_t miclock_next(miclock_t *c, uint32_t done_before, uint32_t done_after, uint32_t dropped,
                      bool waited);

/* The channel was stopped and is being started again, its queue empty. done
 * and dropped: the driver's two counts as they stand, which is where they
 * stood all the while it was stopped. The first read from now on returns
 * buffer number `done`, the first to finish after the start, however long the
 * reader takes to come; if the driver throws buffers away before it does, the
 * oldest it still has. */
void miclock_restart(miclock_t *c, uint32_t done, uint32_t dropped);
