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
