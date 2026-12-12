#include <stdint.h>

#include "core/quietgrid.h"
#include "test_util.h"

/* The firmware's periods while it is quiet, in ticks of 1 ms
 * (main/sleep_gate.h): the look at the power chip, the dark screen's frame,
 * the UI worker, Automatic rotation, the diagnostics line, and the state
 * machine's tick: every other grid point, where it was a half second of its
 * own. */
#define GRID    200u
#define SECOND  1000u
#define DIAG    5000u
#define SM      400u
#define SM_FREE 500u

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
        const uint32_t m = now + quietgrid_wait(now, SM);
        CHECK(m % SM == 0 && m % GRID == 0 && m > now && m - now <= SM);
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
                now += period[i] == SM ? SM_FREE : period[i];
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

TEST_MAIN("quietgrid", {
    test_wait();
    test_one_grid();
})
