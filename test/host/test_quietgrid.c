#include <stdint.h>

#include "core/quietgrid.h"
#include "test_util.h"

/* The firmware's periods while it is quiet, in ticks of 1 ms
 * (main/sleep_gate.h): the look at the power chip, the dark screen's frame,
 * the UI worker, Automatic rotation, the diagnostics line, and the state
 * machine's half second. */
#define GRID   200u
#define SECOND 1000u
#define DIAG   5000u
#define SM     500u

static void test_wait(void)
{
    CHECK_EQ_INT(quietgrid_wait(0, GRID), 200);
    CHECK_EQ_INT(quietgrid_wait(1, GRID), 199);
    CHECK_EQ_INT(quietgrid_wait(199, GRID), 1);
    CHECK_EQ_INT(quietgrid_wait(200, GRID), 200); /* at a grid point: the next one, never 0 */
    CHECK_EQ_INT(quietgrid_wait(12345, SECOND), 655);
    CHECK_EQ_INT(quietgrid_wait(7, 0), 1);
    CHECK_EQ_INT(quietgrid_wait(7, 1), 1);

    /* Wherever a task starts its wait, it ends on a multiple of its period,
     * and a multiple of a longer period is one of the shortest's. */
    for (uint32_t now = 0; now < 3 * DIAG; now += 7) {
        const uint32_t g = now + quietgrid_wait(now, GRID);
        const uint32_t s = now + quietgrid_wait(now, SECOND);
        const uint32_t d = now + quietgrid_wait(now, DIAG);
        CHECK(g % GRID == 0 && g > now && g - now <= GRID);
        CHECK(s % SECOND == 0 && s % GRID == 0 && s > now && s - now <= SECOND);
        CHECK(d % DIAG == 0 && d % GRID == 0 && d > now && d - now <= DIAG);
    }

    /* The long wait: on the grid, half a period away at least, a period from grid point to grid point even when
     * the work at each takes a few ticks. */
    CHECK_EQ_INT(quietgrid_wait_long(5000, DIAG), 5000);
    CHECK_EQ_INT(quietgrid_wait_long(5003, DIAG), 4997);
    CHECK_EQ_INT(quietgrid_wait_long(7500, DIAG), 2500);
    CHECK_EQ_INT(quietgrid_wait_long(7501, DIAG), 7499);
    CHECK_EQ_INT(quietgrid_wait_long(9999, DIAG), 5001);
    for (uint32_t now = 0; now < 3 * DIAG; now += 7) {
        const uint32_t w = quietgrid_wait_long(now, DIAG);
        CHECK((now + w) % DIAG == 0 && w >= DIAG / 2 && w < DIAG + DIAG / 2);
    }

    /* Where the tick count wraps: never 0, never more than a period. */
    for (uint32_t back = 0; back < 3 * DIAG; back += 13) {
        const uint32_t now = UINT32_MAX - back;
        const uint32_t w = quietgrid_wait(now, DIAG);
        CHECK(w >= 1 && w <= DIAG);
    }
}

static void test_near(void)
{
    /* 500 on 200: 600, 1000, 1600, 2000... */
    CHECK_EQ_INT(quietgrid_wait_near(0, SM, GRID), 600);
    CHECK_EQ_INT(quietgrid_wait_near(1, SM, GRID), 599);
    CHECK_EQ_INT(quietgrid_wait_near(599, SM, GRID), 1);
    CHECK_EQ_INT(quietgrid_wait_near(600, SM, GRID), 400);
    CHECK_EQ_INT(quietgrid_wait_near(603, SM, GRID), 397); /* the tick's own work took 3 ms */
    CHECK_EQ_INT(quietgrid_wait_near(1000, SM, GRID), 600);
    CHECK_EQ_INT(quietgrid_wait_near(1600, SM, GRID), 400);
    /* A period that is on the grid already is the plain wait. */
    for (uint32_t now = 0; now < 5000; now += 3) {
        CHECK_EQ_INT(quietgrid_wait_near(now, SECOND, GRID), quietgrid_wait(now, SECOND));
        CHECK_EQ_INT(quietgrid_wait_near(now, GRID, GRID), quietgrid_wait(now, GRID));
    }
    CHECK_EQ_INT(quietgrid_wait_near(5, 0, 0), 1);
    CHECK_EQ_INT(quietgrid_wait_near(150, 100, GRID), 50); /* below the grid: the grid */

    /* An hour of ticks, the task's own work taking 0 to 3 ms each time: every
     * one on the grid, 400 or 600 apart, 7200 of them. */
    uint32_t now = 0, n = 0, last = 0;
    while (now < 3600u * 1000u) {
        now += quietgrid_wait_near(now + n % 4, SM, GRID) + n % 4;
        CHECK(now % GRID == 0);
        CHECK(now - last == 400 || now - last == 600);
        last = now;
        n++;
    }
    CHECK_EQ_INT(n, 7200);

    /* Anywhere, the wrap included: at least 1, less than every + grid. */
    for (uint32_t back = 0; back < 20000; back += 7) {
        const uint32_t a = quietgrid_wait_near(back, SM, GRID);
        const uint32_t b = quietgrid_wait_near(UINT32_MAX - back, SM, GRID);
        CHECK(a >= 1 && a < SM + GRID);
        CHECK(b >= 1 && b < SM + GRID);
    }
}

/* The chip's wake-ups by the clock in a minute: the distinct ticks at which
 * any of the quiet waits ends, each task having started at its own odd tick. */
static int wakeups(int on_grid)
{
    static const uint32_t period[] = {GRID, SECOND, SECOND, SECOND, DIAG, SM};
    static const uint32_t start[]  = {3, 171, 444, 718, 1234, 90};
    enum { N = sizeof(period) / sizeof(period[0]), SPAN = 60000 };
    static uint8_t woke[SPAN + 1];
    memset(woke, 0, sizeof(woke));
    for (int i = 0; i < N; i++) {
        uint32_t now = start[i];
        for (;;) {
            if (!on_grid) {
                now += period[i];
            } else if (period[i] == SM) {
                now += quietgrid_wait_near(now, SM, GRID);
            } else {
                now += quietgrid_wait(now, period[i]);
            }
            if (now > SPAN) {
                break;
            }
            woke[now] = 1;
        }
    }
    int n = 0;
    for (int t = 0; t <= SPAN; t++) {
        n += woke[t];
    }
    return n;
}

static void test_one_grid(void)
{
    /* From now, each on its own: 5 + 3 x 1 + 0.2 + 2 a second, less the few
     * that fall together by chance. On the grid: the shortest period's 5 a
     * second, and nothing else. */
    const int apart = wakeups(0), together = wakeups(1);
    CHECK(apart > 590);
    CHECK_EQ_INT(together, 300);
}

/* The look at the power chip, riding. `ride_every` > 0: the chip is awake for
 * something else every that many ticks (from `phase`), and the look is done
 * then if the last one is half a period old. Returns the looks that a wait's
 * end brought (wake-ups of their own), and checks that no two looks are more
 * than a period apart. */
static int ride_run(uint32_t ride_every, uint32_t phase, int *looks, int *on_grid_ends)
{
    uint32_t last = 0, now = 0;
    int ends = 0;
    *looks = 0, *on_grid_ends = 0;
    while (now < 600000) {
        const uint32_t end = now + quietgrid_wait_ride(now, now - last, GRID);
        /* The first ride at or after last + GRID / 2 and before the wait's end */
        uint32_t ride = UINT32_MAX;
        if (ride_every > 0) {
            const uint32_t from = last + GRID / 2 > now ? last + GRID / 2 : now + 1;
            ride = from <= phase ? phase : phase + (from - phase + ride_every - 1) / ride_every * ride_every;
        }
        if (ride < end) {
            now = ride;
        } else {
            now = end;
            ends++;
            *on_grid_ends += end % GRID == 0;
        }
        CHECK(now > last && now - last <= GRID);
        CHECK(ride < end ? now - last >= GRID / 2 : 1);
        last = now;
        (*looks)++;
    }
    return ends;
}

static void test_ride(void)
{
    CHECK_EQ_INT(quietgrid_wait_ride(200, 0, GRID), 200);  /* looked at a grid point: the next */
    CHECK_EQ_INT(quietgrid_wait_ride(201, 1, GRID), 199);
    CHECK_EQ_INT(quietgrid_wait_ride(300, 0, GRID), 100);  /* looked early, half a period before one: that one */
    CHECK_EQ_INT(quietgrid_wait_ride(301, 0, GRID), 200);  /* nearer than that: a period from the look */
    CHECK_EQ_INT(quietgrid_wait_ride(399, 0, GRID), 200);
    CHECK_EQ_INT(quietgrid_wait_ride(410, 60, GRID), 140); /* woken for a touch since: still a period from the look */
    CHECK_EQ_INT(quietgrid_wait_ride(450, 100, GRID), 100);
    CHECK_EQ_INT(quietgrid_wait_ride(450, 200, GRID), 1);  /* overdue */
    CHECK_EQ_INT(quietgrid_wait_ride(450, 9999, GRID), 1);
    CHECK_EQ_INT(quietgrid_wait_ride(5, 0, 0), 1);

    int looks, on_grid;
    /* Nothing to ride on: every look at a grid point, 5 a second, as the plain grid. */
    int ends = ride_run(0, 0, &looks, &on_grid);
    CHECK_EQ_INT(ends, 3000);
    CHECK_EQ_INT(on_grid, 3000);
    CHECK_EQ_INT(looks, 3000);

    /* A beacon every 102 ms: nearly every look rides, and few waits end by themselves. */
    ends = ride_run(102, 17, &looks, &on_grid);
    CHECK(ends < 100);
    CHECK(looks >= 3000 && looks <= 6000);

    /* Something every 345 ms (an idle Bluetooth link alone): fewer wake-ups of its own than
     * the grid's 3000, never more. */
    ends = ride_run(345, 40, &looks, &on_grid);
    CHECK(ends < 3000);
    CHECK(looks >= 3000 && looks <= 6000);

    /* Any rhythm at all: the bound holds (checked inside), and the looks are never more than
     * twice the grid's. */
    for (uint32_t every = 1; every < 900; every += 7) {
        ends = ride_run(every, every / 3, &looks, &on_grid);
        CHECK(looks >= 3000 && looks <= 6001);
        CHECK(ends <= 3001);
    }
}

TEST_MAIN("quietgrid", {
    test_wait();
    test_near();
    test_one_grid();
    test_ride();
})
