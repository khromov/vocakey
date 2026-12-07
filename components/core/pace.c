#include "core/pace.h"

uint32_t pace_wait(const pace_t *p, uint32_t now, uint32_t gap)
{
    if (!p->sent) {
        return 0;
    }
    /* Not `(int32_t)(last + gap - now) > 0`: past 2^31 ticks (24.8 days) that
     * turns positive again and would wait for weeks. */
    const uint32_t since = now - p->last;
    return since < gap ? gap - since : 0;
}

void pace_sent(pace_t *p, uint32_t now)
{
    p->last = now;
    p->sent = true;
}

uint32_t pace_ble_gap_ms(uint32_t conn_itvl)
{
    if (conn_itvl == 0) {
        return PACE_BLE_GAP_MAX_MS;
    }
    /* Anything past the upper bound is the upper bound: this also keeps the
     * product below from overflowing. */
    if (conn_itvl >= PACE_BLE_GAP_MAX_MS * 8 / 5) {
        return PACE_BLE_GAP_MAX_MS;
    }
    /* Half of conn_itvl x 1.25 ms is conn_itvl x 5/8 ms; rounded up. */
    const uint32_t ms = (conn_itvl * 5 + 7) / 8;
    return ms < PACE_BLE_GAP_MIN_MS ? PACE_BLE_GAP_MIN_MS : ms;
}
