#include "core/audiopath.h"
#include "test_util.h"

static audiopath_want_t want(bool dark, bool recording, bool tone)
{
    audiopath_want_t w = {.dark = dark, .recording = recording, .tone = tone};
    return w;
}

/* The capture task's loop, with a path that does what it is told: a sleep
 * always ends asleep, a wake comes up unless `wake_fails`. Returns what the
 * loop did, and leaves *up as the path then is. */
static audiopath_do_t turn(bool *up, audiopath_want_t w, bool wake_fails)
{
    const audiopath_do_t d = audiopath_next(*up, &w);
    if (d == AUDIOPATH_SLEEP) {
        *up = false;
    } else if (d == AUDIOPATH_WAKE && !wake_fails) {
        *up = true;
    }
    return d;
}

TEST_MAIN("audiopath", {
    /* --- idle: only a dark screen with nothing recording and no tone --- */
    for (int i = 0; i < 8; i++) {
        const audiopath_want_t w = want(i & 4, i & 2, i & 1);
        CHECK_EQ_INT(audiopath_idle(&w), i == 4);
    }

    /* --- the whole table: up or asleep, against what is wanted --- */
    for (int i = 0; i < 8; i++) {
        const audiopath_want_t w = want(i & 4, i & 2, i & 1);
        const bool idle = i == 4;
        CHECK_EQ_INT(audiopath_next(true, &w), idle ? AUDIOPATH_SLEEP : AUDIOPATH_READ);
        CHECK_EQ_INT(audiopath_next(false, &w), idle ? AUDIOPATH_WAIT : AUDIOPATH_WAKE);
    }

    /* --- lit or dimmed: it reads, whatever else goes on, and never sleeps --- */
    bool up = true;
    CHECK_EQ_INT(turn(&up, want(false, false, false), false), AUDIOPATH_READ);
    CHECK_EQ_INT(turn(&up, want(false, true, true), false), AUDIOPATH_READ);
    CHECK(up);

    /* --- the screen goes dark: asleep, and then it waits --- */
    CHECK_EQ_INT(turn(&up, want(true, false, false), false), AUDIOPATH_SLEEP);
    CHECK(!up);
    CHECK_EQ_INT(turn(&up, want(true, false, false), false), AUDIOPATH_WAIT);
    CHECK_EQ_INT(turn(&up, want(true, false, false), false), AUDIOPATH_WAIT);

    /* --- a BOOT press out of the dark: the tone wakes it before the screen is lit --- */
    CHECK_EQ_INT(turn(&up, want(true, false, true), false), AUDIOPATH_WAKE);
    CHECK(up);
    CHECK_EQ_INT(turn(&up, want(true, true, true), false), AUDIOPATH_READ); /* the recording has begun */
    CHECK_EQ_INT(turn(&up, want(false, true, false), false), AUDIOPATH_READ); /* the screen lit, the tone over */
    CHECK_EQ_INT(turn(&up, want(false, false, false), false), AUDIOPATH_READ);

    /* --- a tone in the dark that lights nothing: up while it sounds, asleep again after --- */
    up = false;
    CHECK_EQ_INT(turn(&up, want(true, false, true), false), AUDIOPATH_WAKE);
    CHECK_EQ_INT(turn(&up, want(true, false, true), false), AUDIOPATH_READ);
    CHECK_EQ_INT(turn(&up, want(true, false, false), false), AUDIOPATH_SLEEP);
    CHECK(!up);

    /* --- a tone asked for between the look and the sleep: the next look wakes it --- */
    up = true;
    CHECK_EQ_INT(turn(&up, want(true, false, false), false), AUDIOPATH_SLEEP);
    CHECK_EQ_INT(turn(&up, want(true, false, true), false), AUDIOPATH_WAKE);
    CHECK(up);

    /* --- a recording with the tones muted wakes it by itself --- */
    up = false;
    CHECK_EQ_INT(turn(&up, want(true, true, false), false), AUDIOPATH_WAKE);
    CHECK(up);

    /* --- a wake that fails: tried again for as long as something wants it --- */
    up = false;
    CHECK_EQ_INT(turn(&up, want(true, true, false), true), AUDIOPATH_WAKE);
    CHECK(!up);
    CHECK_EQ_INT(turn(&up, want(true, true, false), true), AUDIOPATH_WAKE);
    CHECK(!up);
    CHECK_EQ_INT(turn(&up, want(true, true, false), false), AUDIOPATH_WAKE);
    CHECK(up);
    /* ...and no longer once nothing does (the tone was dropped, the recording ended): it waits, asleep. It is
     * never told to sleep a path that did not come up: a failed wake has to leave nothing running by itself. */
    up = false;
    CHECK_EQ_INT(turn(&up, want(true, false, true), true), AUDIOPATH_WAKE);
    CHECK_EQ_INT(turn(&up, want(true, false, false), true), AUDIOPATH_WAIT);
    CHECK(!up);
    /* The screen lit meanwhile: wanted again, tone or no tone. */
    CHECK_EQ_INT(turn(&up, want(false, false, false), false), AUDIOPATH_WAKE);
    CHECK(up);

    /* --- what a recording may keep: from its start, but not before the ADC has settled --- */
    CHECK_EQ_INT(audiopath_keep_from_us(5000000, 0, 30000), 5000000);       /* up since boot */
    CHECK_EQ_INT(audiopath_keep_from_us(5000000, 1000000, 30000), 5000000); /* woken long ago */
    CHECK_EQ_INT(audiopath_keep_from_us(5000000, 5004000, 30000), 5034000); /* woken for this recording */
    CHECK_EQ_INT(audiopath_keep_from_us(5000000, 4990000, 30000), 5020000); /* woken by its tone, just before */
    CHECK_EQ_INT(audiopath_keep_from_us(5000000, 4970000, 30000), 5000000); /* settled exactly as it began */
    /* A wake that took long (a slow bus) moves the settling with the ADC's own start, not with the wake's. */
    CHECK_EQ_INT(audiopath_keep_from_us(5000000, 5250000, 30000), 5280000);
})
