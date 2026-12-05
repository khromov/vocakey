#include <stdint.h>

#include "core/pace.h"
#include "test_util.h"

/* usb_send() in main/hid_kbd.c, against a model of a USB host, to show what
 * the floor does to the pace the host sees. Times in us, 1 ms ticks. The task
 * wakes from a delay `lat` us into a tick. The host polls every `poll` us from
 * `phase`, takes a report handed over before the poll, and TinyUSB's task has
 * marked the endpoint ready 30 us later. `fixed` models the pace before the
 * floor: a sleep of `gap` ticks after every report. */
typedef struct {
    int64_t total_us;   /* the first report taken -> the last one taken */
    int64_t min_gap_us; /* the shortest gap between two reports the host saw */
} run_t;

static int64_t s_lat;
static uint32_t tick(int64_t t) { return (uint32_t)(t / 1000); }
static int64_t wake(int64_t t, uint32_t ticks) { return (t / 1000 + ticks) * 1000 + s_lat; }

static run_t type_reports(int64_t start, int n, uint32_t gap, int fixed, int64_t poll, int64_t phase)
{
    pace_t p = {0};
    int64_t t = start, ready = 0, first = 0, prev = 0;
    run_t r = {0, INT64_MAX};
    for (int i = 0; i < n; i++) {
        if (!fixed) {
            const uint32_t w = pace_wait(&p, tick(t), gap);
            if (w > 0) {
                t = wake(t, w);
            }
        }
        while (t < ready) {
            t = wake(t, 1); /* usb_wait_ready(): vTaskDelay(1) until the host has the last one */
        }
        const int64_t taken = phase + ((t - phase) / poll + 1) * poll; /* the first poll after t */
        ready = taken + 30;
        pace_sent(&p, tick(t));
        if (i == 0) {
            first = taken;
        } else if (taken - prev < r.min_gap_us) {
            r.min_gap_us = taken - prev;
        }
        prev = taken;
        if (fixed) {
            t = wake(t, gap);
        }
        t += 20; /* the next character's plan */
    }
    r.total_us = prev - first;
    return r;
}

/* The slowest and fastest of `n` reports over every phase of the host's poll
 * and three wake-up latencies, and the shortest gap the host saw in any. */
typedef struct {
    int64_t lo_us, hi_us, min_gap_us;
} sweep_t;

static sweep_t sweep(int64_t start, int n, uint32_t gap, int fixed, int64_t poll)
{
    static const int64_t lats[] = {5, 40, 400};
    sweep_t s = {INT64_MAX, 0, INT64_MAX};
    for (size_t l = 0; l < sizeof lats / sizeof lats[0]; l++) {
        s_lat = lats[l];
        for (int64_t phase = 0; phase < poll; phase += 61) {
            const run_t r = type_reports(start, n, gap, fixed, poll, phase);
            s.lo_us      = r.total_us < s.lo_us ? r.total_us : s.lo_us;
            s.hi_us      = r.total_us > s.hi_us ? r.total_us : s.hi_us;
            s.min_gap_us = r.min_gap_us < s.min_gap_us ? r.min_gap_us : s.min_gap_us;
        }
    }
    return s;
}

#define BOOT_10S  (10000LL * 1000 + 123)                /* 10 s after boot */
#define NEAR_WRAP ((4294967296LL - 10) * 1000 + 123)    /* 10 ticks before the tick count wraps */
#define N         601                                   /* 600 gaps: 300 characters */

TEST_MAIN("pace", {
    /* --- the first report never waits, whatever the tick --- */
    pace_t p = {0};
    CHECK_EQ_INT(pace_wait(&p, 0, 4), 0);
    CHECK_EQ_INT(pace_wait(&p, 2, 4), 0);
    CHECK_EQ_INT(pace_wait(&p, UINT32_MAX, 4), 0);

    /* --- then the floor, counted from the report before --- */
    pace_sent(&p, 1000);
    CHECK(p.sent);
    CHECK_EQ_INT(pace_wait(&p, 1000, 4), 4);
    CHECK_EQ_INT(pace_wait(&p, 1001, 4), 3);
    CHECK_EQ_INT(pace_wait(&p, 1003, 4), 1);
    CHECK_EQ_INT(pace_wait(&p, 1004, 4), 0);
    CHECK_EQ_INT(pace_wait(&p, 1009, 4), 0); /* a slow poll has used the floor up: no sleep on top */
    CHECK_EQ_INT(pace_wait(&p, 1000, 0), 0); /* no floor */
    pace_sent(&p, 1009);
    CHECK_EQ_INT(pace_wait(&p, 1010, 4), 3); /* from the latest report */

    /* --- the tick count wraps between two reports --- */
    pace_sent(&p, UINT32_MAX - 1);
    CHECK_EQ_INT(pace_wait(&p, UINT32_MAX - 1, 4), 4);
    CHECK_EQ_INT(pace_wait(&p, UINT32_MAX, 4), 3);
    CHECK_EQ_INT(pace_wait(&p, 0, 4), 2);
    CHECK_EQ_INT(pace_wait(&p, 1, 4), 1);
    CHECK_EQ_INT(pace_wait(&p, 2, 4), 0);
    CHECK_EQ_INT(pace_wait(&p, 100, 4), 0);

    /* --- after a long pause, none: a signed `last + gap - now > 0` would wait for weeks past 2^31 ticks --- */
    pace_sent(&p, 5000);
    CHECK_EQ_INT(pace_wait(&p, 5000u + 0x7FFFFFFFu, 4), 0);
    CHECK_EQ_INT(pace_wait(&p, 5000u + 0x80000000u, 4), 0);
    CHECK_EQ_INT(pace_wait(&p, 5000u + 0x80000005u, 4), 0); /* signed: 2^31 - 1 ticks */
    CHECK_EQ_INT(pace_wait(&p, 5000u + 0xFFFFFFF0u, 4), 0);
    CHECK_EQ_INT(pace_wait(&p, 5000u - 1u, 4), 0);
    /* A whole number of wraps (49.7 days) plus less than the gap: the rest of the gap, never more. */
    CHECK_EQ_INT(pace_wait(&p, 5000u + 1u, 4), 3);
    {
        uint32_t worst = 0, x = 0x12345678u;
        for (int i = 0; i < 100000; i++) {
            x = x * 1664525u + 1013904223u;
            pace_sent(&p, x);
            const uint32_t now = x * 2654435761u + (uint32_t)i;
            const uint32_t w   = pace_wait(&p, now, 4);
            worst              = w > worst ? w : worst;
        }
        CHECK(worst <= 4);
    }

    /* --- what the host sees, typing 300 characters (600 reports after the first) --- */
    {
        /* A host that polls every 4 ms (bInterval 5, rounded down to a power of two):
         * before, a 6 ms sleep after each report: alternating 4/8 ms gaps, 12 ms per character. */
        const sweep_t old6 = sweep(BOOT_10S, N, 6, 1, 4000);
        CHECK(old6.lo_us >= 600 * 6000 - 4000 && old6.hi_us <= 600 * 6000 + 4000);
        CHECK_EQ_INT(old6.min_gap_us, 4000);
        /* The floor at 4: one report on every poll, 8 ms per character, never a gap under 4 ms.
         * At most one poll goes by empty, once: when the first report went out later in its tick
         * than the task wakes for the next one, and the host polled in between. The wait for
         * ready then puts the reports a tick behind the polls, where they stay. */
        const sweep_t new4 = sweep(BOOT_10S, N, 4, 0, 4000);
        CHECK_EQ_INT(new4.lo_us, 600 * 4000);
        CHECK(new4.hi_us <= 600 * 4000 + 4000);
        CHECK_EQ_INT(new4.min_gap_us, 4000);
        /* The same across the tick count's wrap. */
        const sweep_t wrap4 = sweep(NEAR_WRAP, N, 4, 0, 4000);
        CHECK_EQ_INT(wrap4.lo_us, 600 * 4000);
        CHECK(wrap4.hi_us <= 600 * 4000 + 4000);
        CHECK_EQ_INT(wrap4.min_gap_us, 4000);
        /* The floor at 6 gives back the old pace. */
        const sweep_t new6 = sweep(BOOT_10S, N, 6, 0, 4000);
        CHECK_EQ_INT(new6.lo_us, old6.lo_us);
        CHECK_EQ_INT(new6.hi_us, old6.hi_us);
        CHECK_EQ_INT(new6.min_gap_us, old6.min_gap_us);

        /* A host that keeps bInterval's 5 ms: 12 -> 10 ms per character. */
        const sweep_t old6_5 = sweep(BOOT_10S, N, 6, 1, 5000);
        CHECK(old6_5.lo_us >= 600 * 6000 - 5000 && old6_5.hi_us <= 600 * 6000 + 5000);
        const sweep_t new4_5 = sweep(BOOT_10S, N, 4, 0, 5000);
        CHECK_EQ_INT(new4_5.lo_us, 600 * 5000);
        CHECK_EQ_INT(new4_5.hi_us, 600 * 5000);
        CHECK_EQ_INT(new4_5.min_gap_us, 5000);

        /* A host that polls faster than asked (every 1 ms): the floor is the pace, one report per
         * 4 ticks; a gap can be as short as 3 ms, after the first report, which goes out mid-tick. */
        const sweep_t new4_1 = sweep(BOOT_10S, N, 4, 0, 1000);
        CHECK(new4_1.lo_us >= 600 * 4000 - 1000 && new4_1.hi_us <= 600 * 4000 + 1000);
        CHECK(new4_1.min_gap_us >= 3000);
    }

    /* --- Bluetooth: half the connection interval (units of 1.25 ms), rounded up, 2..12 ms --- */
    CHECK_EQ_INT(pace_ble_gap_ms(0), 12);  /* not known: the old fixed gap */
    CHECK_EQ_INT(pace_ble_gap_ms(6), 4);   /* 7.5 ms, the shortest interval there is: 3.75 */
    CHECK_EQ_INT(pace_ble_gap_ms(9), 6);   /* 11.25 ms: 5.625 */
    CHECK_EQ_INT(pace_ble_gap_ms(12), 8);  /* 15 ms (macOS): 7.5 */
    CHECK_EQ_INT(pace_ble_gap_ms(16), 10); /* 20 ms: exactly 10 */
    CHECK_EQ_INT(pace_ble_gap_ms(17), 11); /* 21.25 ms: 10.625 */
    CHECK_EQ_INT(pace_ble_gap_ms(18), 12); /* 22.5 ms: 11.25 */
    CHECK_EQ_INT(pace_ble_gap_ms(24), 12); /* 30 ms: 15, never slower than before */
    CHECK_EQ_INT(pace_ble_gap_ms(36), 12); /* 45 ms */
    CHECK_EQ_INT(pace_ble_gap_ms(3200), 12);                         /* 4 s, the longest */
    CHECK_EQ_INT(pace_ble_gap_ms(UINT16_MAX), 12);
    CHECK_EQ_INT(pace_ble_gap_ms(UINT32_MAX), 12);                   /* no overflow */
    CHECK_EQ_INT(pace_ble_gap_ms(1), 2);   /* below the shortest interval: the lower bound */
    CHECK_EQ_INT(pace_ble_gap_ms(3), 2);
    CHECK_EQ_INT(pace_ble_gap_ms(4), 3);
    {
        uint32_t prev = 0;
        for (uint32_t itvl = 1; itvl <= 3200; itvl++) { /* to 4 s, the longest */
            const uint32_t g = pace_ble_gap_ms(itvl);
            CHECK(g >= PACE_BLE_GAP_MIN_MS && g <= PACE_BLE_GAP_MAX_MS);
            CHECK(g >= prev); /* a longer interval never paces faster */
            prev = g;
            /* At most two reports per interval (two gaps cover it, in 1/8 ms), unless the old 12 ms
             * caps the gap; and less than a whole ms more than half of it. */
            if (g < PACE_BLE_GAP_MAX_MS && g > PACE_BLE_GAP_MIN_MS) {
                CHECK(2 * g * 8 >= itvl * 10);
                CHECK((g - 1) * 2 * 8 < itvl * 10);
            }
        }
    }
});
