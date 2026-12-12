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
