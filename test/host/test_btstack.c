#include "core/btstack.h"
#include "test_util.h"

#define KB 1024u

/* One step as main/ble_kbd.c takes it: look, do what the look says with the outcome `how`, record it. Returns what
 * was done. */
static btstack_act_t step(btstack_rec_t *r, bool want, bool waited, btstack_result_t how, uint32_t *wait)
{
    const btstack_act_t act = btstack_next(r, want, waited);
    uint32_t w = 0;
    if (act == BTSTACK_START) w = btstack_started(r, how);
    if (act == BTSTACK_STOP) w = btstack_stopped(r, how);
    if (act == BTSTACK_ADVERTISE) btstack_spoke(r);
    if (wait != NULL) *wait = w;
    return act;
}

TEST_MAIN("btstack", {
    /* --- the look, with nothing failed: every pair of (running, wanted) --- */
    {
        btstack_rec_t r = {0};
        for (int waited = 0; waited < 2; waited++) {
            r.up = false;
            CHECK_EQ_INT(btstack_next(&r, false, waited), BTSTACK_KEEP); /* off at power-on: nothing is started */
            CHECK_EQ_INT(btstack_next(&r, true, waited), BTSTACK_START);
            r.up = true;
            CHECK_EQ_INT(btstack_next(&r, false, waited), BTSTACK_STOP); /* off means down, not merely silent */
            CHECK_EQ_INT(btstack_next(&r, true, waited), BTSTACK_KEEP);  /* up and on the air: as it should be */
        }
    }

    /* --- off and on again, any number of times: each stop is followed by a start, never by nothing --- */
    {
        btstack_rec_t r = {0};
        for (int cycle = 0; cycle < 10; cycle++) {
            CHECK_EQ_INT(step(&r, true, true, BTSTACK_OK, NULL), BTSTACK_START);
            CHECK(r.up && r.begun && r.fails == 0 && !r.silent && !r.stuck);
            CHECK_EQ_INT(step(&r, true, true, BTSTACK_OK, NULL), BTSTACK_KEEP);
            CHECK_EQ_INT(step(&r, false, true, BTSTACK_OK, NULL), BTSTACK_STOP);
            CHECK(!r.up && r.begun && r.fails == 0 && !r.stuck);
            CHECK_EQ_INT(step(&r, false, true, BTSTACK_OK, NULL), BTSTACK_KEEP);
            CHECK(!btstack_failed(&r, true) && !btstack_failed(&r, false));
        }
    }

    /* --- a start that failed with nothing left behind: again after 1 s, then twice as long, 32 s at most --- */
    {
        btstack_rec_t r = {0};
        static const uint32_t want[] = {1000, 2000, 4000, 8000, 16000, 32000, 32000, 32000};
        for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
            uint32_t wait = 0;
            CHECK_EQ_INT(step(&r, true, true, BTSTACK_FAILED, &wait), BTSTACK_START);
            CHECK_EQ_INT(wait, want[i]);
            CHECK(!r.up && !r.begun && !r.stuck);
            CHECK_EQ_INT(r.fails, i + 1);
            /* Until that wait is over nothing is tried; the screens say it did not start */
            CHECK_EQ_INT(btstack_next(&r, true, false), BTSTACK_KEEP);
            CHECK(btstack_failed(&r, true));
            CHECK(!btstack_failed(&r, false)); /* switched off meanwhile: nothing to complain of */
        }
        for (int i = 0; i < 1000; i++) {
            CHECK_EQ_INT(btstack_started(&r, BTSTACK_FAILED), 32000); /* however often: the count stops, the wait stays */
        }
        CHECK_EQ_INT(r.fails, 255);
        /* A person at the switch does not wait: off, then on again, and it is tried at once */
        CHECK_EQ_INT(btstack_next(&r, false, true), BTSTACK_KEEP);
        CHECK_EQ_INT(btstack_next(&r, true, true), BTSTACK_START);
        /* One that works ends it, and a failure after that starts at 1 s again */
        CHECK_EQ_INT(btstack_started(&r, BTSTACK_OK), 0);
        CHECK(r.up && r.begun && r.fails == 0 && !btstack_failed(&r, true));
        CHECK_EQ_INT(btstack_stopped(&r, BTSTACK_OK), 0);
        CHECK_EQ_INT(btstack_started(&r, BTSTACK_FAILED), 1000);
    }

    /* --- a stop the host would not begin: still up, off the air, and tried again while the switch stays off --- */
    {
        btstack_rec_t r = {0};
        (void)btstack_started(&r, BTSTACK_OK);
        static const uint32_t want[] = {1000, 2000, 4000, 8000, 16000, 32000, 32000};
        for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
            uint32_t wait = 0;
            CHECK_EQ_INT(step(&r, false, true, BTSTACK_FAILED, &wait), BTSTACK_STOP);
            CHECK_EQ_INT(wait, want[i]);
            CHECK(r.up && r.silent && !r.stuck);
            CHECK_EQ_INT(btstack_next(&r, false, false), BTSTACK_KEEP); /* not before its wait is over */
            CHECK(!btstack_failed(&r, false));
        }
        /* The wait over, with nobody at the switch: the stop is tried again, and this time it works */
        CHECK_EQ_INT(step(&r, false, true, BTSTACK_OK, NULL), BTSTACK_STOP);
        CHECK(!r.up && !r.silent && r.fails == 0);
        CHECK_EQ_INT(btstack_next(&r, false, true), BTSTACK_KEEP);

        /* Switched on again while the stop was still failing: nothing to bring up, it only speaks again, at once */
        (void)btstack_started(&r, BTSTACK_OK);
        (void)btstack_stopped(&r, BTSTACK_FAILED);
        CHECK_EQ_INT(btstack_next(&r, true, false), BTSTACK_ADVERTISE);
        btstack_spoke(&r);
        CHECK(r.up && !r.silent && r.fails == 0);
        CHECK_EQ_INT(btstack_next(&r, true, false), BTSTACK_KEEP);
    }

    /* --- the failures of one wish do not hold the other back, nor lengthen its waits --- */
    {
        btstack_rec_t r = {0};
        (void)btstack_started(&r, BTSTACK_FAILED);
        (void)btstack_started(&r, BTSTACK_FAILED);
        (void)btstack_started(&r, BTSTACK_FAILED); /* three failed starts: the next wait would be 8 s */
        CHECK_EQ_INT(btstack_started(&r, BTSTACK_OK), 0);
        CHECK_EQ_INT(btstack_stopped(&r, BTSTACK_FAILED), 1000); /* the first failed stop waits 1 s */
        CHECK_EQ_INT(btstack_stopped(&r, BTSTACK_FAILED), 2000);
        CHECK_EQ_INT(btstack_stopped(&r, BTSTACK_OK), 0);
        CHECK_EQ_INT(btstack_started(&r, BTSTACK_FAILED), 1000); /* and the first failed start after it, 1 s again */
        /* A failed start waiting, and the switch goes off and on within the wait: on is tried at the switch's look */
        CHECK_EQ_INT(btstack_next(&r, true, false), BTSTACK_KEEP);
        CHECK_EQ_INT(btstack_next(&r, false, false), BTSTACK_KEEP);
        CHECK_EQ_INT(btstack_next(&r, true, true), BTSTACK_START);
    }

    /* --- half way: nothing more is tried, whatever is wanted and however long it waits --- */
    for (int from_stop = 0; from_stop < 2; from_stop++) {
        btstack_rec_t r = {0};
        if (from_stop) {
            (void)btstack_started(&r, BTSTACK_OK);
            CHECK_EQ_INT(btstack_stopped(&r, BTSTACK_STUCK), 0); /* a teardown that returned an error */
        } else {
            CHECK_EQ_INT(btstack_started(&r, BTSTACK_STUCK), 0); /* a host ESP-IDF could not finish making */
        }
        CHECK(r.stuck && !r.up);
        for (int want = 0; want < 2; want++) {
            for (int waited = 0; waited < 2; waited++) {
                CHECK_EQ_INT(btstack_next(&r, want, waited), BTSTACK_KEEP);
            }
        }
        /* Never a retry loop: no wait is handed out, and a thousand looks later it is the same */
        for (int i = 0; i < 1000; i++) {
            CHECK_EQ_INT(step(&r, i & 1, true, BTSTACK_OK, NULL), BTSTACK_KEEP);
        }
        CHECK(r.stuck && !r.up);
        CHECK(btstack_failed(&r, true));   /* switched on, it says it did not start */
        CHECK(!btstack_failed(&r, false)); /* switched off, it says "off" (the log says the rest) */
    }

    /* --- every record: a look never starts what is up, never stops what is down, never acts when stuck --- */
    for (unsigned bits = 0; bits < 32; bits++) {
        for (unsigned fails = 0; fails < 3; fails++) {
            for (int want = 0; want < 2; want++) {
                for (int waited = 0; waited < 2; waited++) {
                    const btstack_rec_t r = {.up = bits & 1, .begun = bits & 2, .silent = bits & 4, .stuck = bits & 8,
                                             .tried_on = bits & 16, .fails = (uint8_t)fails};
                    const btstack_act_t act = btstack_next(&r, want, waited);
                    if (r.stuck) CHECK_EQ_INT(act, BTSTACK_KEEP);
                    if (act == BTSTACK_START) CHECK(!r.up && want);
                    if (act == BTSTACK_STOP) CHECK(r.up && !want);
                    if (act == BTSTACK_ADVERTISE) CHECK(r.up && want && r.silent);
                    /* The switch's own look (or a wait that is over) always acts on a difference, unless stuck */
                    if (waited && !r.stuck && r.up != (bool)want) CHECK(act != BTSTACK_KEEP);
                    /* "Did not start" only of a stack that is wanted and is not up */
                    if (btstack_failed(&r, want)) CHECK(want && !r.up);
                }
            }
        }
    }

    /* --- where a dictation is typed --- */
    /* Bluetooth on, a computer paired and connected: Bluetooth, cable or no cable */
    CHECK_EQ_INT(btstack_typing(true, true, true, false), BTSTACK_TYPE_BLE);
    CHECK_EQ_INT(btstack_typing(true, true, true, true), BTSTACK_TYPE_BLE);
    /* ...paired and away: nowhere, and not into whatever is on the cable */
    CHECK_EQ_INT(btstack_typing(true, true, false, true), BTSTACK_TYPE_NONE);
    CHECK_EQ_INT(btstack_typing(true, true, false, false), BTSTACK_TYPE_NONE);
    /* The switch on and the stack down (starting, or its start failed): `bonded` is what the store last held, the
     * link is not ready, and the answer is the same "nowhere". This is the case a stack that answers "nobody is
     * paired" while it is down would send to USB */
    {
        btstack_rec_t r = {0};
        (void)btstack_started(&r, BTSTACK_FAILED);
        CHECK(btstack_failed(&r, true));
        const bool remembered_bonded = true; /* main/ble_kbd.c: the store's last word, or flash's at power-on */
        CHECK_EQ_INT(btstack_typing(true, remembered_bonded, false, true), BTSTACK_TYPE_NONE);
        (void)btstack_started(&r, BTSTACK_STUCK);
        CHECK_EQ_INT(btstack_typing(true, remembered_bonded, false, true), BTSTACK_TYPE_NONE);
        /* With nothing ever paired, a stack that did not start changes nothing: USB, as with it up */
        CHECK_EQ_INT(btstack_typing(true, false, false, true), BTSTACK_TYPE_USB);
    }
    /* Bluetooth on with nothing paired, or off whatever is paired: USB, or nowhere without a computer on it */
    CHECK_EQ_INT(btstack_typing(true, false, false, true), BTSTACK_TYPE_USB);
    CHECK_EQ_INT(btstack_typing(true, false, false, false), BTSTACK_TYPE_NONE);
    for (int bonded = 0; bonded < 2; bonded++) {
        for (int ready = 0; ready < 2; ready++) {
            CHECK_EQ_INT(btstack_typing(false, bonded, ready, true), BTSTACK_TYPE_USB);
            CHECK_EQ_INT(btstack_typing(false, bonded, ready, false), BTSTACK_TYPE_NONE);
        }
    }
    /* Never both, and never Bluetooth with the switch off or nothing paired */
    for (unsigned b = 0; b < 16; b++) {
        const bool on = b & 1, bonded = b & 2, ready = b & 4, usb = b & 8;
        const btstack_type_t t = btstack_typing(on, bonded, ready, usb);
        if (t == BTSTACK_TYPE_BLE) CHECK(on && bonded && ready);
        if (t == BTSTACK_TYPE_USB) CHECK(usb && !(on && bonded));
    }

    /* --- room: both the whole and the largest piece --- */
    CHECK(btstack_room(BTSTACK_ROOM_FREE, BTSTACK_ROOM_BLOCK));
    CHECK(!btstack_room(BTSTACK_ROOM_FREE - 1, BTSTACK_ROOM_BLOCK));
    CHECK(!btstack_room(BTSTACK_ROOM_FREE, BTSTACK_ROOM_BLOCK - 1));
    CHECK(!btstack_room(0, 0));
    CHECK(!btstack_room(4096 * KB, 4 * KB)); /* plenty, in crumbs */
    CHECK(!btstack_room(40 * KB, 40 * KB));  /* enough for the start alone, in one piece: nothing left over */
    /* The board as measured, with Bluetooth down: 192 KB and more free at power-on (the boot log: 158 KB left
     * after the 34 KB it took, the largest block 84 KB or more). With it up, 104 KB at a dictation's lowest
     * (PERF_REPORT.md), so 138 KB with it down. A start is refused at none of them */
    CHECK(btstack_room(192 * KB, 84 * KB));
    CHECK(btstack_room(138 * KB, 31 * KB));
    /* The floor is what a start takes and nearly as much again */
    CHECK(BTSTACK_ROOM_FREE >= BTSTACK_COST + 28 * KB);
    CHECK(BTSTACK_ROOM_BLOCK >= 2 * 4096);

    /* --- the pairing window: opened by the first start since power-on, left alone by every later one --- */
    {
        const int64_t win = 180 * 1000000LL;
        btstack_rec_t r = {0};
        /* Off at power-on and switched on an hour later: the window opens then, as it always did */
        const int64_t t0 = 3600 * 1000000LL;
        int64_t until = btstack_pair_until(&r, t0, 0, win);
        CHECK(until == t0 + win);
        (void)btstack_started(&r, BTSTACK_OK);
        /* Off and on inside the window: it ends when it would have */
        (void)btstack_stopped(&r, BTSTACK_OK);
        CHECK(btstack_pair_until(&r, t0 + 60 * 1000000LL, until, win) == until);
        /* Off and on after it shut: it stays shut, so the switch is no way to pair a new computer */
        const int64_t late = t0 + 2 * win;
        CHECK(btstack_pair_until(&r, late, until, win) == until);
        CHECK(btstack_pair_until(&r, late, until, win) < late);
        /* A window opened on purpose (Pair a computer) and still open across an off and on: kept as well */
        until = late + win;
        CHECK(btstack_pair_until(&r, late + 1000000, until, win) == until);
        /* A first start that failed is not a start: the one that works opens the window */
        btstack_rec_t f = {0};
        (void)btstack_started(&f, BTSTACK_FAILED);
        CHECK(btstack_pair_until(&f, 5000000, 0, win) == 5000000 + win);
    }
})
