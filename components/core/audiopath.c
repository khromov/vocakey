#include "core/audiopath.h"

bool audiopath_idle(const audiopath_want_t *w)
{
    return w->dark && !w->recording && !w->tone;
}

bool audiopath_amp_off(const audiopath_want_t *w)
{
    return w->dark && w->quiet;
}

audiopath_do_t audiopath_next(bool up, bool amp_on, const audiopath_want_t *w)
{
    const bool idle = audiopath_idle(w);
    if (up) {
        return idle ? AUDIOPATH_SLEEP : AUDIOPATH_READ;
    }
    if (!idle) {
        return AUDIOPATH_WAKE;
    }
    return amp_on == audiopath_amp_off(w) ? AUDIOPATH_AMP : AUDIOPATH_WAIT;
}

int64_t audiopath_keep_from_us(int64_t began_us, int64_t adc_on_us, int64_t settle_us)
{
    if (adc_on_us == 0) {
        return began_us; /* up since boot: long settled */
    }
    const int64_t settled_us = adc_on_us + settle_us;
    return began_us > settled_us ? began_us : settled_us;
}
