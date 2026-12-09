#include "core/audiopath.h"

bool audiopath_idle(const audiopath_want_t *w)
{
    return w->dark && !w->recording && !w->tone;
}

audiopath_do_t audiopath_next(bool up, const audiopath_want_t *w)
{
    const bool idle = audiopath_idle(w);
    if (up) {
        return idle ? AUDIOPATH_SLEEP : AUDIOPATH_READ;
    }
    return idle ? AUDIOPATH_WAIT : AUDIOPATH_WAKE;
}

int64_t audiopath_keep_from_us(int64_t began_us, int64_t adc_on_us, int64_t settle_us)
{
    if (adc_on_us == 0) {
        return began_us; /* up since boot: long settled */
    }
    const int64_t settled_us = adc_on_us + settle_us;
    return began_us > settled_us ? began_us : settled_us;
}
