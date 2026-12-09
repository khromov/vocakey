#include "core/tonegate.h"

void tonegate_asked(tonegate_window_t *w, int64_t now_us)
{
    if (w->waiting == 0 && now_us >= w->until_us) {
        w->from_us = now_us; /* the window before has closed: this tone opens a new one */
    }
    w->waiting++;
    w->until_us = TONEGATE_NEVER;
}

/* One fewer tone waiting; with none left, the window ends when the last one
 * that played does (before it began, if none did: an empty window). */
static void settle(tonegate_window_t *w)
{
    if (w->waiting > 0) {
        w->waiting--;
    }
    if (w->waiting == 0) {
        w->until_us = w->end_us;
    }
}

void tonegate_played(tonegate_window_t *w, int64_t write_us, int64_t tone_us, int64_t buffer_us,
                     int64_t ring_us)
{
    /* Queued behind samples that have not played yet, it follows them with no
     * gap. With nothing queued, it waits at most for the buffer being played.
     * tx_free_us is itself an upper bound: the tone before may have finished
     * up to a buffer earlier, leaving I2S idle and this one waiting a buffer,
     * so the later of the two. */
    const int64_t idle  = write_us + buffer_us;
    const int64_t start = w->tx_free_us > idle ? w->tx_free_us : idle;
    w->tx_free_us       = start + tone_us;
    w->end_us           = w->tx_free_us + ring_us;
    settle(w);
}

void tonegate_dropped(tonegate_window_t *w) { settle(w); }

bool tonegate_silent(const tonegate_window_t *w, int64_t now_us)
{
    /* until_us is TONEGATE_NEVER while a tone waits, so the count is only
     * what says so by name. */
    return w->waiting == 0 && now_us >= w->until_us;
}

size_t tonegate_keep(const tonegate_t *g, const int16_t *in, size_t n, int64_t last_us,
                     uint32_t period_ns, int16_t *out, int64_t *last_kept_us)
{
    size_t kept = 0;
    for (size_t i = 0; i < n; i++) {
        const int64_t t = last_us - (int64_t)((uint64_t)(n - 1 - i) * period_ns / 1000u);
        const bool muted = t >= g->mute_from_us && t < g->mute_until_us;
        if (t >= g->open_us && t < g->close_us && !muted) {
            out[kept++] = in[i]; /* kept <= i, so out == in is safe */
            if (last_kept_us != NULL) {
                *last_kept_us = t;
            }
        }
    }
    return kept;
}

uint32_t miclock_next(miclock_t *c, uint32_t done_before, uint32_t done_after, uint32_t dropped,
                      bool waited)
{
    const uint32_t newest = done_after - 1;
    /* The one after the last, skipping any the driver threw away since. */
    uint32_t idx = c->started ? c->last + 1 + (dropped - c->dropped) : newest;
    /* A read that waited got the first buffer to finish after it began. When
     * the count says otherwise, either the count has drifted (silent reads,
     * an emptied queue) or the reader was held up mid-read with buffers
     * queued, which makes a read look as if it waited. A backlog is gone
     * within a read or two, after which the reads stop waiting; drift goes
     * on disagreeing on every read. So resync only when it persists. */
    if (waited && idx != done_before) {
        if (++c->disagree >= MICLOCK_RESYNC) {
            idx         = done_before;
            c->disagree = 0;
        }
    } else {
        c->disagree = 0;
    }
    if ((int32_t)(idx - newest) > 0) {
        idx = newest;
    }
    c->last    = idx;
    c->dropped = dropped;
    c->started = true;
    return idx;
}

void miclock_restart(miclock_t *c, uint32_t done, uint32_t dropped)
{
    c->last     = done - 1; /* the one before the first: miclock_next() counts on from it */
    c->dropped  = dropped;
    c->disagree = 0;
    c->started  = true;
}
