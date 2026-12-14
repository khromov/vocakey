#include "core/btstack.h"

#define RETRY_FIRST_MS 1000u
#define RETRY_MAX_MS   32000u

btstack_act_t btstack_next(const btstack_rec_t *r, bool want, bool waited)
{
    if (r->stuck) {
        return BTSTACK_KEEP;
    }
    /* The last try of this very wish failed, and its wait is not over. */
    const bool held = r->fails > 0 && r->tried_on == want && !waited;
    if (!r->up) {
        return want && !held ? BTSTACK_START : BTSTACK_KEEP;
    }
    if (!want) {
        return held ? BTSTACK_KEEP : BTSTACK_STOP;
    }
    return r->silent ? BTSTACK_ADVERTISE : BTSTACK_KEEP;
}

/* One more try of `on` that changed nothing: how long until the next. */
static uint32_t failed(btstack_rec_t *r)
{
    if (r->fails < UINT8_MAX) {
        r->fails++;
    }
    uint32_t wait = RETRY_FIRST_MS;
    for (unsigned i = 1; i < r->fails && wait < RETRY_MAX_MS; i++) {
        wait *= 2;
    }
    return wait < RETRY_MAX_MS ? wait : RETRY_MAX_MS;
}

/* A try of `on` begins: what the other wish's tries came to no longer counts. */
static void trying(btstack_rec_t *r, bool on)
{
    if (r->tried_on != on) {
        r->fails = 0;
    }
    r->tried_on = on;
}

uint32_t btstack_started(btstack_rec_t *r, btstack_result_t how)
{
    trying(r, true);
    switch (how) {
    case BTSTACK_OK:
        r->up     = true;
        r->begun  = true;
        r->silent = false;
        r->fails  = 0;
        return 0;
    case BTSTACK_STUCK:
        r->up    = false;
        r->stuck = true;
        return 0;
    case BTSTACK_FAILED:
    default:
        r->up = false;
        return failed(r);
    }
}

uint32_t btstack_stopped(btstack_rec_t *r, btstack_result_t how)
{
    trying(r, false);
    switch (how) {
    case BTSTACK_OK:
        r->up     = false;
        r->silent = false;
        r->fails  = 0;
        return 0;
    case BTSTACK_STUCK:
        r->up     = false;
        r->silent = false;
        r->stuck  = true;
        return 0;
    case BTSTACK_FAILED:
    default:
        r->silent = true; /* still up, with its link closed and its advertising stopped */
        return failed(r);
    }
}

void btstack_spoke(btstack_rec_t *r)
{
    r->silent = false;
    r->fails  = 0;
}

bool btstack_failed(const btstack_rec_t *r, bool want)
{
    return want && !r->up && (r->stuck || (r->tried_on && r->fails > 0));
}

bool btstack_room(size_t free_bytes, size_t largest_block)
{
    return free_bytes >= BTSTACK_ROOM_FREE && largest_block >= BTSTACK_ROOM_BLOCK;
}

int64_t btstack_pair_until(const btstack_rec_t *r, int64_t now_us, int64_t until_us, int64_t window_us)
{
    return r->begun ? until_us : now_us + window_us;
}

btstack_type_t btstack_typing(bool on, bool bonded, bool ble_ready, bool usb_up)
{
    if (on && bonded) {
        return ble_ready ? BTSTACK_TYPE_BLE : BTSTACK_TYPE_NONE;
    }
    return usb_up ? BTSTACK_TYPE_USB : BTSTACK_TYPE_NONE;
}
