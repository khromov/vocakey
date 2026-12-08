#include "core/tonegate.h"
#include "test_util.h"

/* 1 us per sample keeps the arithmetic readable: sample i of n, the last taken
 * at L, was taken at L - (n - 1 - i). */
#define US 1000u

TEST_MAIN("tonegate", {
    /* --- a tone's window: asked, played, rung out --- */
    tonegate_window_t w = {0};
    tonegate_asked(&w, 1000);
    CHECK_EQ_INT(w.from_us, 1000);
    CHECK(w.until_us == TONEGATE_NEVER); /* not played yet: its end is unknown */
    /* Written at 1100 with I2S idle: starts by 1100 + one 5 ms buffer, lasts 34 ms, rings 10 ms. */
    tonegate_played(&w, 1100, 34000, 5000, 10000);
    CHECK_EQ_INT(w.until_us, 1100 + 5000 + 34000 + 10000);
    CHECK_EQ_INT(w.tx_free_us, 1100 + 5000 + 34000);

    /* --- a press while the release tone still sounds joins its window --- */
    tonegate_asked(&w, 30000);
    CHECK_EQ_INT(w.from_us, 1000);
    CHECK(w.until_us == TONEGATE_NEVER);
    /* Queued behind the release tone's samples: follows them without a gap. */
    tonegate_played(&w, 30100, 34000, 5000, 10000);
    CHECK_EQ_INT(w.until_us, 40100 + 34000 + 10000);

    /* --- written just before the tone ahead's upper bound: I2S may already be idle, so it can wait a buffer --- */
    {
        tonegate_window_t x = {0};
        tonegate_asked(&x, 1000);
        tonegate_played(&x, 1000, 34000, 5000, 10000); /* tx_free 40000, though it may have ended at 35000 */
        tonegate_asked(&x, 39900);
        tonegate_played(&x, 39900, 34000, 5000, 10000);
        CHECK_EQ_INT(x.until_us, 39900 + 5000 + 34000 + 10000);
    }

    /* --- once it has rung out, the next tone opens a new window --- */
    tonegate_asked(&w, 200000);
    CHECK_EQ_INT(w.from_us, 200000);
    tonegate_played(&w, 200000, 40000, 5000, 10000);
    CHECK_EQ_INT(w.until_us, 255000);

    /* --- two asked, one played: still open until the other is settled --- */
    tonegate_asked(&w, 300000);
    tonegate_asked(&w, 300010);
    tonegate_played(&w, 300020, 34000, 5000, 10000);
    CHECK(w.until_us == TONEGATE_NEVER);
    tonegate_dropped(&w); /* muted while it waited */
    CHECK_EQ_INT(w.until_us, 300020 + 5000 + 34000 + 10000);
    CHECK_EQ_INT(w.waiting, 0);

    /* --- a window whose only tone was dropped mutes nothing --- */
    tonegate_asked(&w, 500000);
    tonegate_dropped(&w);
    CHECK(w.until_us < w.from_us);
    CHECK_EQ_INT(w.waiting, 0);
    tonegate_dropped(&w); /* an extra settle does not go negative */
    CHECK_EQ_INT(w.waiting, 0);

    /* --- silent: nothing waiting, and the last tone has died away --- */
    {
        tonegate_window_t s = {0};
        CHECK(tonegate_silent(&s, 0)); /* there has never been a tone */
        tonegate_asked(&s, 1000);
        CHECK(!tonegate_silent(&s, 1000));
        CHECK(!tonegate_silent(&s, 900000000)); /* however long it waits to play */
        tonegate_played(&s, 1100, 34000, 5000, 10000);
        CHECK(!tonegate_silent(&s, 1100 + 5000 + 34000)); /* played out, still ringing */
        CHECK(!tonegate_silent(&s, 1100 + 5000 + 34000 + 10000 - 1));
        CHECK(tonegate_silent(&s, 1100 + 5000 + 34000 + 10000));
        /* A second tone asked for behind the first: not silent until it is settled too. */
        tonegate_asked(&s, 60000);
        tonegate_asked(&s, 60010);
        tonegate_played(&s, 60020, 34000, 5000, 10000);
        CHECK(!tonegate_silent(&s, 900000000));
        tonegate_dropped(&s);
        CHECK(!tonegate_silent(&s, 60020 + 5000 + 34000 + 10000 - 1));
        CHECK(tonegate_silent(&s, 60020 + 5000 + 34000 + 10000));
        /* A tone that was dropped without playing leaves it as silent as it was. */
        tonegate_asked(&s, 200000);
        CHECK(!tonegate_silent(&s, 200000));
        tonegate_dropped(&s);
        CHECK(tonegate_silent(&s, 200000));
    }

    /* --- keep: the recording's start --- */
    int16_t in[10], out[10];
    for (int i = 0; i < 10; i++) in[i] = (int16_t)(i + 1);
    /* Samples taken at 100..109; the recording began at 104. */
    tonegate_t g = {.open_us = 104, .close_us = TONEGATE_NEVER, .mute_from_us = 0, .mute_until_us = 0};
    CHECK_EQ_INT(tonegate_keep(&g, in, 10, 109, US, out, NULL), 6);
    CHECK_EQ_INT(out[0], 5);
    CHECK_EQ_INT(out[5], 10);

    /* --- keep: the press tone was asked for before the recording began and dies away inside this buffer --- */
    g = (tonegate_t){.open_us = 100, .close_us = TONEGATE_NEVER, .mute_from_us = 90, .mute_until_us = 107};
    CHECK_EQ_INT(tonegate_keep(&g, in, 10, 109, US, out, NULL), 3);
    CHECK_EQ_INT(out[0], 8);

    /* --- keep: a tone still waiting to play mutes everything from when it was asked for --- */
    g = (tonegate_t){.open_us = 0, .close_us = TONEGATE_NEVER, .mute_from_us = 105, .mute_until_us = TONEGATE_NEVER};
    CHECK_EQ_INT(tonegate_keep(&g, in, 10, 109, US, out, NULL), 5);
    CHECK_EQ_INT(out[4], 5);

    /* --- keep: a window inside the buffer cuts out its middle, in place --- */
    int16_t buf[10];
    for (int i = 0; i < 10; i++) buf[i] = (int16_t)(i + 1);
    g = (tonegate_t){.open_us = 0, .close_us = TONEGATE_NEVER, .mute_from_us = 102, .mute_until_us = 105};
    CHECK_EQ_INT(tonegate_keep(&g, buf, 10, 109, US, buf, NULL), 7);
    CHECK_EQ_INT(buf[1], 2);
    CHECK_EQ_INT(buf[2], 6); /* 3, 4, 5 (taken at 102..104) are gone */
    CHECK_EQ_INT(buf[6], 10);

    /* --- keep: the button's click, just before the release, is cut off with everything after it --- */
    for (int i = 0; i < 10; i++) buf[i] = (int16_t)(i + 1);
    g = (tonegate_t){.open_us = 0, .close_us = 106, .mute_from_us = 0, .mute_until_us = 0};
    CHECK_EQ_INT(tonegate_keep(&g, buf, 10, 109, US, buf, NULL), 6);
    CHECK_EQ_INT(buf[5], 6); /* taken at 105, the last before the cut */
    int64_t last_kept = -1;
    for (int i = 0; i < 10; i++) buf[i] = (int16_t)(i + 1);
    g.close_us = 106;
    CHECK_EQ_INT(tonegate_keep(&g, buf, 10, 109, US, buf, &last_kept), 6);
    CHECK_EQ_INT((int)last_kept, 105); /* what the recorder trims back to when a cut reaches into the past */
    g.close_us = 100;        /* closed before anything in this buffer */
    last_kept = -1;
    CHECK_EQ_INT(tonegate_keep(&g, in, 10, 109, US, out, &last_kept), 0);
    CHECK_EQ_INT((int)last_kept, -1); /* nothing kept: left alone */

    /* --- keep: the real clock, 16 kHz in 80-sample buffers --- */
    int16_t pcm[80];
    for (int i = 0; i < 80; i++) pcm[i] = 1;
    /* Buffer finished at 10000 us: its samples were taken from about 5063 us on. */
    g = (tonegate_t){.open_us = 5000, .close_us = TONEGATE_NEVER, .mute_from_us = 0, .mute_until_us = 0};
    CHECK_EQ_INT(tonegate_keep(&g, pcm, 80, 10000, 62500, pcm, NULL), 80);
    g.open_us = 10001;
    CHECK_EQ_INT(tonegate_keep(&g, pcm, 80, 10000, 62500, pcm, NULL), 0);
    g.open_us = 7500; /* half way: the 41 taken at 7500 and after */
    CHECK_EQ_INT(tonegate_keep(&g, pcm, 80, 10000, 62500, pcm, NULL), 41);

    /* --- miclock: a reader that keeps up waits on every read --- */
    miclock_t c = {0};
    CHECK_EQ_INT(miclock_next(&c, 0, 1, 0, true), 0);
    CHECK_EQ_INT(miclock_next(&c, 1, 2, 0, true), 1);
    CHECK_EQ_INT(miclock_next(&c, 2, 3, 0, true), 2);
    /* Woken late, with two more finished meanwhile: still the first after it began. */
    CHECK_EQ_INT(miclock_next(&c, 3, 6, 0, true), 3);

    /* --- miclock: catching up on queued buffers counts them off in order --- */
    CHECK_EQ_INT(miclock_next(&c, 6, 6, 0, false), 4);
    CHECK_EQ_INT(miclock_next(&c, 6, 6, 0, false), 5);
    CHECK_EQ_INT(miclock_next(&c, 6, 7, 0, true), 6);

    /* --- miclock: buffers the driver dropped unread are skipped --- */
    CHECK_EQ_INT(miclock_next(&c, 30, 30, 2, false), 9); /* 7 and 8 were dropped */
    CHECK_EQ_INT(miclock_next(&c, 30, 30, 2, false), 10);

    /* --- miclock: silent reads during a reconfiguration took no buffer; the count resyncs --- */
    miclock_t r = {0};
    CHECK_EQ_INT(miclock_next(&r, 0, 1, 0, true), 0);
    CHECK_EQ_INT(miclock_next(&r, 1, 1, 0, false), 0); /* would be 1, which has not finished */
    CHECK_EQ_INT(miclock_next(&r, 1, 1, 0, true), 0);
    CHECK_EQ_INT(miclock_next(&r, 1, 2, 0, true), 1);

    /* --- miclock: an emptied queue (channel re-enabled) loses buffers without a drop count --- */
    /* 1..4 vanished. Waiting says it is 5; one waited read could also be a held-up reader with a backlog, so the
     * count stands until MICLOCK_RESYNC reads in a row disagree, then it resyncs. */
    miclock_t q = {0};
    CHECK_EQ_INT(miclock_next(&q, 0, 1, 0, true), 0);
    CHECK_EQ_INT(miclock_next(&q, 5, 6, 0, true), 1);
    CHECK_EQ_INT(miclock_next(&q, 6, 7, 0, true), 2);
    CHECK_EQ_INT(miclock_next(&q, 7, 8, 0, true), 7);
    CHECK_EQ_INT(miclock_next(&q, 8, 9, 0, true), 8);

    /* --- miclock: the channel stopped and started again (the audio path asleep while the screen was dark) --- */
    /* The reader's last read was buffer 99. 100 and 101 finished after it and were thrown away at the stop; 102 is
     * the first after the start. Zeroed, the first read is the newest buffer, and the count goes on from there. */
    miclock_t fresh = {0};
    CHECK_EQ_INT(miclock_next(&fresh, 102, 103, 0, true), 102);
    CHECK_EQ_INT(miclock_next(&fresh, 103, 104, 0, true), 103);
    /* Counting on instead would time the first reads by buffers from before the stop, until it resyncs. */
    miclock_t stale = {.last = 99, .started = true};
    CHECK_EQ_INT(miclock_next(&stale, 102, 103, 0, true), 100);
    CHECK_EQ_INT(miclock_next(&stale, 103, 104, 0, true), 101);
    CHECK_EQ_INT(miclock_next(&stale, 104, 105, 0, true), 104);
    /* A reader that comes to a started channel late (another task started it) finds buffers waiting: they are timed
     * as the newest, late by at most what waited, never early, and exactly once it has caught up. */
    miclock_t late = {0};
    CHECK_EQ_INT(miclock_next(&late, 105, 105, 0, false), 104); /* was 102 */
    CHECK_EQ_INT(miclock_next(&late, 105, 105, 0, false), 104); /* was 103 */
    CHECK_EQ_INT(miclock_next(&late, 105, 105, 0, false), 104); /* was 104 */
    CHECK_EQ_INT(miclock_next(&late, 105, 106, 0, true), 105);

    /* --- miclock: a reader held up mid-read with a backlog is not drift --- */
    /* It had 96..99 queued; the read took long because it was preempted, not because it waited. The count is
     * right, and the backlog then drains without waiting. */
    miclock_t p = {.last = 95, .started = true};
    CHECK_EQ_INT(miclock_next(&p, 100, 101, 0, true), 96);
    CHECK_EQ_INT(miclock_next(&p, 101, 101, 0, false), 97);
    CHECK_EQ_INT(miclock_next(&p, 101, 101, 0, false), 98);
    CHECK_EQ_INT(miclock_next(&p, 101, 101, 0, false), 99);
    CHECK_EQ_INT(miclock_next(&p, 101, 101, 0, false), 100);
    CHECK_EQ_INT(miclock_next(&p, 101, 102, 0, true), 101);

    /* --- miclock: the numbering wraps --- */
    miclock_t z = {0};
    CHECK(miclock_next(&z, 0xFFFFFFFFu, 0u, 0, true) == 0xFFFFFFFFu);
    CHECK(miclock_next(&z, 0u, 1u, 0, true) == 0u);
    CHECK(miclock_next(&z, 1u, 1u, 0, false) == 0u); /* 1 has not finished */
    /* Counting past the newest across the wrap: last 0xFFFFFFFF, newest 0xFFFFFFFF, so the count says 0 --
     * which has not finished. Only a wrap-aware comparison catches it. */
    miclock_t wr = {.last = 0xFFFFFFFFu, .started = true};
    CHECK(miclock_next(&wr, 0xFFFFFFFFu, 0u, 0, false) == 0xFFFFFFFFu);
})
