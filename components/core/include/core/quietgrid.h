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

/* For a tick that is to come every `every` ticks on average while only the
 * grid points of `grid` are to be had (the state machine's half second on
 * the 200 ms grid): ticks to wait at `now` for the next of the grid points
 * that are nearest the multiples of `every`, halfway taken as the later one.
 * With 500 on 200 those are 600, 1000, 1600, 2000 and so on: waits of 600
 * and 400 in turn, 500 on average, so what is counted in such ticks keeps its
 * length. At least 1 and less than `every` + `grid`. A `grid` of 0 is taken
 * as 1, and an `every` below `grid` as `grid`. */
uint32_t quietgrid_wait_near(uint32_t now, uint32_t every, uint32_t grid);

/* For the one wait whose work may be done early, whenever the chip is awake
 * for something else (a radio's wake-up), as long as it is never done later
 * than `period` after the last time: the look at the power chip for PWR.
 * `since` is how long ago that last time was, in ticks.
 *
 * The wait ends at the next grid point when that comes half a period to one
 * period after the last time; a grid point sooner than that is left out (the
 * work was only just done), and the wait ends a full period after the last
 * time instead. So work that is only ever done at the grid points stays on
 * them, work done early finds its way back to them, and two times are never
 * more than `period` apart. 1 to `period`; 1 when the last time is a period
 * ago or more. */
uint32_t quietgrid_wait_ride(uint32_t now, uint32_t since, uint32_t period);
