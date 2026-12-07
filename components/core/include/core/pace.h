/* The least time between two keyboard reports.
 *
 * A USB report waits for the host to take the one before it (tud_hid_ready()),
 * so the host's poll sets the pace. CONFIG_VOCAKEY_KEY_INTERVAL_MS is a floor
 * on top of that, counted from the report before rather than slept after it,
 * so the floor and the wait for the poll overlap instead of adding up.
 *
 * A Bluetooth report goes out at the next connection event, so the floor
 * there comes from the connection interval (pace_ble_gap_ms()).
 *
 * Times are FreeRTOS ticks, a count that wraps. Pure, so the arithmetic has a
 * host test (test/host/test_pace.c). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Zeroed, nothing has been sent yet. */
typedef struct {
    uint32_t last; /* the tick the previous report was handed over in */
    bool sent;     /* there was one */
} pace_t;

/* Ticks to wait at tick `now` so that the next report goes out at least `gap`
 * ticks after the previous one: 0 for the first report, or once that is past.
 * Counted as now - last in unsigned arithmetic, so a tick count that wrapped
 * in between subtracts right, and no pause, however long, asks for more than
 * `gap`. (A pause of a whole number of wraps, 49.7 days at 1 kHz, plus less
 * than `gap` ticks waits out the rest of the gap once.) */
uint32_t pace_wait(const pace_t *p, uint32_t now, uint32_t gap);

/* A report was handed over at tick `now`. */
void pace_sent(pace_t *p, uint32_t now);

/* The Bluetooth floor's bounds, in ms. The upper one is the fixed 12 ms gap
 * Bluetooth typing had before it followed the interval: never slower than
 * that. */
#define PACE_BLE_GAP_MIN_MS 2
#define PACE_BLE_GAP_MAX_MS 12

/* The floor between two Bluetooth reports, in ms, for a connection interval
 * of `conn_itvl` in the stack's units of 1.25 ms (0: not known). Half an
 * interval, rounded up to a whole ms: one keystroke, a press and its release,
 * per connection event on average, and never more. Then clamped to
 * PACE_BLE_GAP_MIN_MS..PACE_BLE_GAP_MAX_MS; an interval not known is the
 * upper bound. At 7.5, 11.25, 15, 30 and 45 ms: 4, 6, 8, 12 and 12 ms. */
uint32_t pace_ble_gap_ms(uint32_t conn_itvl);
