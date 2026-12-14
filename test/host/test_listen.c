#include "core/listen.h"
#include "test_util.h"

enum { LONG = 12, HOUR = 3600 };
/* ESP-IDF's reasons, as listen_why() takes them */
enum { TIMEOUT_4WAY = 15, GONE = 201, AUTH_FAIL = 202, ASSOC_FAIL = 203, HANDSHAKE = 204, INACTIVE = 4, TOOMANY = 5 };

/* An access point, as far as this rule goes. It takes a listen interval up
 * to `most` (0: none at all), and answers a longer one with `reason`. */
typedef struct {
    unsigned most, reason;
} ap_t;

/* main/net_wifi.c's part: the station joins saying listen_announce(), Battery
 * saver on, and tells the record how each attempt ended. Returns the number
 * that got an address, 0 if none of `limit` attempts did; *tries: how many
 * it took. */
static unsigned join(listen_t *l, const ap_t *ap, unsigned limit, unsigned *tries)
{
    for (*tries = 1; *tries <= limit; (*tries)++) {
        const unsigned said = listen_announce(l, LONG, true);
        if (said <= ap->most) {
            (void)listen_joined(l);
            return said;
        }
        (void)listen_failed(l, said, ap->reason);
    }
    return 0;
}

TEST_MAIN("listen", {
    listen_t l = {0};
    unsigned tries;

    /* --- what is said --- */
    CHECK_EQ_INT(listen_announce(&l, LONG, true), LONG);
    CHECK_EQ_INT(listen_announce(&l, 5, true), 5);
    CHECK_EQ_INT(listen_announce(&l, LISTEN_SAFE, true), LISTEN_SAFE);
    CHECK_EQ_INT(listen_announce(&l, 2, true), 2);
    /* The quiet at every beacon: ESP-IDF's own number, as when the field is left alone */
    CHECK_EQ_INT(listen_announce(&l, 1, true), LISTEN_SAFE);
    CHECK_EQ_INT(listen_announce(&l, 0, true), LISTEN_SAFE);
    /* Battery saver off: there is no quiet to listen that far apart in, and the access point is told what it always
     * was, whatever the build's number */
    for (unsigned want = 0; want <= LONG; want++) {
        CHECK_EQ_INT(listen_announce(&l, want, false), LISTEN_SAFE);
    }
    /* Given up, or trying the safe one: it in place of a longer one, and a shorter one as it was */
    for (int trying = 0; trying < 2; trying++) {
        l = (listen_t){.safe = !trying, .trying = trying};
        CHECK_EQ_INT(listen_announce(&l, LONG, true), LISTEN_SAFE);
        CHECK_EQ_INT(listen_announce(&l, 4, true), LISTEN_SAFE);
        CHECK_EQ_INT(listen_announce(&l, 2, true), 2);
        CHECK_EQ_INT(listen_announce(&l, 0, true), LISTEN_SAFE);
    }

    /* --- why an attempt failed --- */
    CHECK_EQ_INT(listen_why(GONE), LISTEN_WHY_ABSENT);
    CHECK_EQ_INT(listen_why(210), LISTEN_WHY_ABSENT);
    CHECK_EQ_INT(listen_why(211), LISTEN_WHY_ABSENT);
    CHECK_EQ_INT(listen_why(212), LISTEN_WHY_ABSENT);
    CHECK_EQ_INT(listen_why(TIMEOUT_4WAY), LISTEN_WHY_KEY);
    CHECK_EQ_INT(listen_why(HANDSHAKE), LISTEN_WHY_KEY);
    CHECK_EQ_INT(listen_why(AUTH_FAIL), LISTEN_WHY_KEY);
    CHECK_EQ_INT(listen_why(14), LISTEN_WHY_KEY);
    CHECK_EQ_INT(listen_why(ASSOC_FAIL), LISTEN_WHY_OTHER); /* status 51 arrives as this */
    CHECK_EQ_INT(listen_why(INACTIVE), LISTEN_WHY_OTHER);   /* the request was not answered */
    CHECK_EQ_INT(listen_why(TOOMANY), LISTEN_WHY_OTHER);    /* status 17 */
    CHECK_EQ_INT(listen_why(2), LISTEN_WHY_OTHER);          /* taken, then sent away */
    CHECK_EQ_INT(listen_why(200), LISTEN_WHY_OTHER);

    /* --- it does not get in --- */
    /* An access point that takes any number: the first request */
    l = (listen_t){0};
    CHECK_EQ_INT(join(&l, &(ap_t){65535, ASSOC_FAIL}, 9, &tries), LONG);
    CHECK_EQ_INT(tries, 1);
    CHECK(!l.safe && l.worked);
    /* One that takes 5 at most, however it says so (refuses, does not answer, sends the station away, is "full"): three
     * attempts, then in with the safe number, which stays */
    static const unsigned how[] = {ASSOC_FAIL, INACTIVE, 2, TOOMANY, 39, 205};
    for (unsigned i = 0; i < sizeof(how) / sizeof(how[0]); i++) {
        const ap_t ap = {5, how[i]};
        l             = (listen_t){0};
        CHECK_EQ_INT(join(&l, &ap, 9, &tries), LISTEN_SAFE);
        CHECK_EQ_INT(tries, LISTEN_FAILS + 1);
        CHECK(l.safe && !l.trying);
        CHECK_EQ_INT(join(&l, &ap, 9, &tries), LISTEN_SAFE);
        CHECK_EQ_INT(tries, 1);
    }
    /* One that refuses whatever is said: the safe number is tried once in four, nothing is given up, and when the
     * access point takes the station again it is with the long number, unless that was the safe one's turn */
    l = (listen_t){0};
    static const unsigned turns[] = {LONG, LONG, LONG, LISTEN_SAFE, LONG, LONG, LONG, LISTEN_SAFE, LONG};
    for (unsigned i = 0; i < sizeof(turns) / sizeof(turns[0]); i++) {
        CHECK_EQ_INT(listen_announce(&l, LONG, true), turns[i]);
        const listen_act_t act = listen_failed(&l, turns[i], ASSOC_FAIL);
        CHECK_EQ_INT(act, i % 4 == 2 ? LISTEN_TRY_SAFE : i % 4 == 3 ? LISTEN_TRY_LONG : LISTEN_AS_BEFORE);
        CHECK(!l.safe);
    }
    CHECK_EQ_INT(listen_joined(&l), LISTEN_AS_BEFORE);
    CHECK(!l.safe);
    /* Fewer than three, then in: nothing is tried, and the count starts again (an access point that still held an old
     * association refuses the first request, sometimes the second) */
    l = (listen_t){0};
    for (int round = 0; round < 5; round++) {
        CHECK_EQ_INT(listen_failed(&l, LONG, ASSOC_FAIL), LISTEN_AS_BEFORE);
        CHECK_EQ_INT(listen_failed(&l, LONG, ASSOC_FAIL), LISTEN_AS_BEFORE);
        CHECK_EQ_INT(listen_joined(&l), LISTEN_AS_BEFORE);
        CHECK_EQ_INT(l.fails, 0);
    }
    CHECK(!l.safe && !l.trying);
    /* No access point of that name (switched off, out of range) says nothing, however often: the count stays, and so
     * does a try of the safe number that has not been answered yet */
    l = (listen_t){0};
    CHECK_EQ_INT(listen_failed(&l, LONG, ASSOC_FAIL), LISTEN_AS_BEFORE);
    for (int i = 0; i < 50; i++) {
        CHECK_EQ_INT(listen_failed(&l, LONG, GONE), LISTEN_AS_BEFORE);
    }
    CHECK_EQ_INT(l.fails, 1);
    CHECK_EQ_INT(listen_failed(&l, LONG, ASSOC_FAIL), LISTEN_AS_BEFORE);
    CHECK_EQ_INT(listen_failed(&l, LONG, ASSOC_FAIL), LISTEN_TRY_SAFE);
    for (int i = 0; i < 50; i++) {
        CHECK_EQ_INT(listen_failed(&l, LISTEN_SAFE, GONE), LISTEN_AS_BEFORE);
    }
    CHECK(l.trying);
    CHECK_EQ_INT(listen_joined(&l), LISTEN_GIVEN_UP);
    CHECK(l.safe);
    /* A wrong password, on credentials that never had an address: a failed key exchange, which the number has nothing
     * to do with. Never the safe number's turn */
    static const unsigned key[] = {TIMEOUT_4WAY, HANDSHAKE, AUTH_FAIL};
    for (unsigned i = 0; i < 3; i++) {
        l = (listen_t){0};
        CHECK_EQ_INT(join(&l, &(ap_t){0, key[i]}, 20, &tries), 0);
        CHECK(!l.safe && !l.trying);
        CHECK_EQ_INT(l.fails, 0);
        CHECK_EQ_INT(listen_announce(&l, LONG, true), LONG);
    }
    /* The same failures on credentials that have worked are not a wrong password: an access point whose key exchange
     * fails when the station comes back saying the long number gets the safe one */
    l = (listen_t){0};
    CHECK_EQ_INT(listen_joined(&l), LISTEN_AS_BEFORE);
    CHECK_EQ_INT(join(&l, &(ap_t){5, HANDSHAKE}, 9, &tries), LISTEN_SAFE);
    CHECK_EQ_INT(tries, LISTEN_FAILS + 1);
    CHECK(l.safe);
    /* The safe number, or a shorter one, said (Battery saver off; a build with a short number): nothing counts */
    for (unsigned said = 0; said <= LISTEN_SAFE; said++) {
        l = (listen_t){.worked = true};
        for (int i = 0; i < 10; i++) {
            CHECK_EQ_INT(listen_failed(&l, said, ASSOC_FAIL), LISTEN_AS_BEFORE);
        }
        CHECK(!l.safe && !l.trying);
        CHECK_EQ_INT(l.fails, 0);
    }
    /* A number just above it counts */
    l = (listen_t){0};
    CHECK_EQ_INT(listen_failed(&l, LISTEN_SAFE + 1, ASSOC_FAIL), LISTEN_AS_BEFORE);
    CHECK_EQ_INT(listen_failed(&l, LISTEN_SAFE + 1, ASSOC_FAIL), LISTEN_AS_BEFORE);
    CHECK_EQ_INT(listen_failed(&l, LISTEN_SAFE + 1, ASSOC_FAIL), LISTEN_TRY_SAFE);
    /* Given up: nothing more is counted or tried */
    l = (listen_t){.safe = true, .worked = true};
    for (int i = 0; i < 10; i++) {
        CHECK_EQ_INT(listen_failed(&l, LISTEN_SAFE, ASSOC_FAIL), LISTEN_AS_BEFORE);
    }
    CHECK(l.safe && !l.trying);
    CHECK_EQ_INT(listen_joined(&l), LISTEN_AS_BEFORE);

    /* --- it does not hold --- */
    /* Three losses while listening that far apart, each within six hours of the last: the third gives it up */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, true, false, 1000));
    CHECK(!listen_lost(&l, LONG, true, false, 1000 + 2 * HOUR));
    CHECK(!l.safe);
    CHECK(listen_lost(&l, LONG, true, false, 1000 + 4 * HOUR)); /* a key renewal that fails every two hours */
    CHECK(l.safe);
    CHECK_EQ_INT(listen_announce(&l, LONG, true), LISTEN_SAFE);
    CHECK(!listen_lost(&l, LONG, true, false, 1000 + 5 * HOUR)); /* and nothing counts after that */
    /* From the very start (0 s is a time like any other) */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, true, false, 0));
    CHECK(!listen_lost(&l, LONG, true, false, 5));
    CHECK(listen_lost(&l, LONG, true, false, 10));
    /* The last second inside six hours counts on; at six hours the one before is forgotten */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, true, false, 100));
    CHECK(!listen_lost(&l, LONG, true, false, 100 + LISTEN_STABLE_S - 1));
    CHECK_EQ_INT(l.drops, 2);
    CHECK(!listen_lost(&l, LONG, true, false, 100 + 2 * LISTEN_STABLE_S - 1));
    CHECK_EQ_INT(l.drops, 1);
    CHECK(!l.safe);
    /* One a night (an access point restarted every night) never does */
    l = (listen_t){0};
    for (uint32_t day = 0; day < 400; day++) {
        CHECK(!listen_lost(&l, LONG, true, false, day * 24 * HOUR));
        CHECK_EQ_INT(l.drops, 1);
    }
    /* Lost while the station listened to every beacon: not the number's doing, at any pace */
    l = (listen_t){0};
    for (uint32_t t = 0; t < 10; t++) {
        CHECK(!listen_lost(&l, LONG, false, false, t * 60));
        CHECK(!listen_lost(&l, LONG, false, true, t * 60 + 30));
    }
    CHECK_EQ_INT(l.drops, 0);
    /* ...and they neither count nor excuse the ones that are */
    CHECK(!listen_lost(&l, LONG, true, false, 1000));
    CHECK(!listen_lost(&l, LONG, false, false, 1100));
    CHECK(!listen_lost(&l, LONG, true, false, 1200));
    CHECK(listen_lost(&l, LONG, true, false, 1300));
    /* The safe number, or a shorter one, said: nothing to give up */
    for (unsigned said = 0; said <= LISTEN_SAFE; said++) {
        l = (listen_t){0};
        for (uint32_t t = 0; t < 10; t++) {
            CHECK(!listen_lost(&l, said, true, t % 2, t * 60));
        }
        CHECK(!l.safe);
        CHECK_EQ_INT(l.drops, 0);
    }
    /* The seconds wrap after 136 years; the differences still hold */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, true, false, UINT32_MAX - 100));
    CHECK(!listen_lost(&l, LONG, true, false, UINT32_MAX - 50));
    CHECK(listen_lost(&l, LONG, true, false, 100));

    /* --- a beacon timeout, and the disconnection it ends in --- */
    /* One loss, however long the probes took */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, true, true, 500));
    CHECK(!listen_lost(&l, LONG, true, false, 505));
    CHECK_EQ_INT(l.drops, 1);
    /* The next link is another matter, a second after: three links lost in half a minute are three (the time between
     * two does not make them one) */
    (void)listen_joined(&l);
    CHECK(!listen_lost(&l, LONG, true, false, 510));
    CHECK_EQ_INT(l.drops, 2);
    (void)listen_joined(&l);
    CHECK(listen_lost(&l, LONG, true, false, 520));
    /* A timeout the link survives counts, and so does the next one on the same link; then its disconnection does not */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, true, true, 100));
    CHECK(!listen_lost(&l, LONG, true, true, 200));
    CHECK_EQ_INT(l.drops, 2);
    CHECK(!listen_lost(&l, LONG, true, false, 300));
    CHECK_EQ_INT(l.drops, 2);
    (void)listen_joined(&l);
    CHECK(listen_lost(&l, LONG, true, true, 400)); /* the third, on a link that holds: given up */
    /* A timeout while it listened to every beacon was not counted, so the disconnection in the quiet is */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, false, true, 100));
    CHECK(!listen_lost(&l, LONG, true, false, 200));
    CHECK_EQ_INT(l.drops, 1);
    /* A counted timeout, then the link ends awake: neither twice nor carried to the next link */
    l = (listen_t){0};
    CHECK(!listen_lost(&l, LONG, true, true, 100));
    CHECK(!listen_lost(&l, LONG, false, false, 200));
    CHECK(!l.timed_out);
    CHECK(!listen_lost(&l, LONG, true, false, 300));
    CHECK_EQ_INT(l.drops, 2);

    /* --- the two together --- */
    /* Counted apart: two failed attempts and two losses give nothing up */
    l = (listen_t){0};
    CHECK_EQ_INT(listen_failed(&l, LONG, ASSOC_FAIL), LISTEN_AS_BEFORE);
    CHECK_EQ_INT(listen_failed(&l, LONG, ASSOC_FAIL), LISTEN_AS_BEFORE);
    (void)listen_joined(&l);
    CHECK(!listen_lost(&l, LONG, true, false, 100));
    CHECK(!listen_lost(&l, LONG, true, false, 200));
    CHECK(!l.safe && !l.trying);
    /* The case the first rule missed: a link is lost in the quiet, and every attempt to come back is taken and then
     * sent away before an address. Three of those, and the safe number gets in */
    l = (listen_t){0};
    (void)listen_joined(&l);
    CHECK(!listen_lost(&l, LONG, true, false, 100));
    CHECK_EQ_INT(join(&l, &(ap_t){5, TIMEOUT_4WAY}, 9, &tries), LISTEN_SAFE);
    CHECK_EQ_INT(tries, LISTEN_FAILS + 1);
    CHECK(l.safe);

    /* --- the credentials it is about --- */
    l = (listen_t){0};
    CHECK(listen_credentials(&l, "home", "secret"));
    l.safe = true;
    CHECK(!listen_credentials(&l, "home", "secret")); /* the same again (setup opened and left): what was learned stays */
    CHECK(l.safe);
    CHECK(listen_credentials(&l, "home", "secret2")); /* another password */
    CHECK(!l.safe && !l.worked && l.drops == 0);
    l.safe = true;
    CHECK(listen_credentials(&l, "work", "secret2")); /* another network */
    CHECK(!l.safe);
    CHECK(listen_credentials(&l, "wor", "ksecret2")); /* not the same though the letters are */
    CHECK(listen_credentials(&l, "", ""));
    CHECK(l.key != 0);
    CHECK(!listen_credentials(&l, "", ""));

    /* --- joining again for the number --- */
    /* Battery saver switched on with a link that said 3: at the next quiet, not before */
    CHECK(!listen_rejoin(LISTEN_SAFE, LONG, true, false));
    CHECK(listen_rejoin(LISTEN_SAFE, LONG, true, true));
    /* Given up on a link that holds (a beacon timeout it survived): at once, since it is quiet */
    CHECK(listen_rejoin(LONG, LISTEN_SAFE, true, true));
    /* Battery saver switched off: there is no quiet, so the link keeps the number it has */
    CHECK(!listen_rejoin(LONG, LISTEN_SAFE, true, false));
    /* The number is the one to say, or there is no link */
    CHECK(!listen_rejoin(LONG, LONG, true, true));
    CHECK(!listen_rejoin(LISTEN_SAFE, LONG, false, true));
})
