/* One grid for every wait by the clock while the chip may sleep.
 *
 * Asleep, each timer that runs out is a wake-up of its own: the chip comes
 * up, runs one task for a fraction of a millisecond and goes down again, and
 * most of what that costs is the coming up and the going down. A wait of
 * "a period from now" ends wherever its task happened to start it, so five
 * tasks make five wake-ups. A wait "until the tick count's next multiple of
 * the period" ends for every task on the same tick, whoever started it when:
 * the tick count is one, and every period here is a multiple of the shortest.
 * So the chip wakes once, at the shortest period's grid points, for all of
 * them (main/sleep_gate.h has the periods).
 *
 * Times are FreeRTOS ticks, a count that wraps. Where it wraps (2^32 is no
 * multiple of the periods) the grid shifts once, for every task alike: one
 * wait is shorter than its period, none longer. Pure, so the arithmetic has a
 * host test (test/host/test_quietgrid.c). */
#pragma once

#include <stdint.h>

/* Ticks to wait at tick `now` for the next grid point of `period`: the tick
 * count's next multiple of it, strictly after `now`. 1 to `period`; a period
 * of 0 is taken as 1. */
uint32_t quietgrid_wait(uint32_t now, uint32_t period);

/* The same for a wait whose work counts what happened since the last time
 * (the diagnostics line, which calls a task that did not run in its window
 * wedged): a grid point less than half a period away is passed over for the
 * one after it. Half a period to one and a half, and exactly `period` from
 * one grid point to the next. */
uint32_t quietgrid_wait_long(uint32_t now, uint32_t period);
