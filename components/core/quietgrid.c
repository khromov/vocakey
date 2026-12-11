#include "core/quietgrid.h"

uint32_t quietgrid_wait(uint32_t now, uint32_t period)
{
    if (period == 0) {
        period = 1;
    }
    return period - now % period;
}

uint32_t quietgrid_wait_long(uint32_t now, uint32_t period)
{
    const uint32_t wait = quietgrid_wait(now, period);
    return wait < period - period / 2 ? wait + period : wait;
}

uint32_t quietgrid_wait_near(uint32_t now, uint32_t every, uint32_t grid)
{
    if (grid == 0) {
        grid = 1;
    }
    if (every < grid) {
        every = grid;
    }
    /* The multiple of `every` at or before now, and the two after it: the
     * grid point nearest one of the three is after now. In 64 bits: near its
     * end the tick count's multiples do not fit in 32. */
    const uint64_t t  = now;
    const uint64_t at = t - t % every;
    for (int k = 0; k < 2; k++) {
        const uint64_t aim  = at + (uint64_t)k * every;
        const uint64_t near = (aim + grid / 2) / grid * grid;
        if (near > t) {
            return (uint32_t)(near - t);
        }
    }
    const uint64_t aim = at + 2 * (uint64_t)every;
    return (uint32_t)((aim + grid / 2) / grid * grid - t);
}

uint32_t quietgrid_wait_ride(uint32_t now, uint32_t since, uint32_t period)
{
    if (period == 0) {
        period = 1;
    }
    if (since >= period) {
        return 1; /* due already */
    }
    const uint32_t wait = quietgrid_wait(now, period);
    const uint32_t gap  = since + wait; /* from the last time to that grid point */
    if (gap <= period && gap >= period - period / 2) {
        return wait;
    }
    return period - since;
}
