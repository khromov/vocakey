/* Wi-Fi's listen interval: how many beacons apart the station tells the
 * access point it may listen, in the request that joins it (802.11's Listen
 * Interval field, in beacon intervals). The access point holds what it has
 * for a dozing station at least that long, and may refuse a number it finds
 * too large (status 51). The quiet sleeps by the same number (sleepgate.h,
 * main/net_wifi.c): ESP-IDF has one field for what it says and what it
 * sleeps by, so another number takes another association. (What it sleeps
 * by it rounds to the access point's DTIM period, which can come to more
 * than it said: docs/hardware.md. Nothing here can see that.)
 *
 * This is the rule for which number to say, and for giving a long one up.
 *
 * Which: the number the firmware was built with
 * (CONFIG_VOCAKEY_QUIET_LISTEN_BEACONS) only while Battery saver is on,
 * since only then is there a quiet to listen that far apart in. With it off
 * the station says LISTEN_SAFE, as it did before any of this, and an access
 * point that minds a long number never sees one. Switched on later, the
 * station says the long number at its next association, and
 * listen_rejoin() says when to make one for it: at a quiet's start.
 *
 * Giving it up: the station says the long number until this network shows
 * it cannot take it, and LISTEN_SAFE from then on, until the next restart
 * or other credentials (listen_credentials()). Two things show it:
 *
 *   - It does not get in. LISTEN_FAILS attempts in a row end without an
 *     address, whatever the reason (ESP-IDF reports status 51 as it reports
 *     nearly every refusal; an access point may also not answer, or take
 *     the station and send it away), except two: no access point of that
 *     name was found, which says nothing; and a failed key exchange on
 *     credentials that have not had an address yet, which is a wrong
 *     password. Then one attempt says LISTEN_SAFE. If that gets an address,
 *     the long number is given up; if not, it was not the number, and the
 *     station says the long one again. Less than LISTEN_FAILS is ordinary:
 *     an access point that still holds the association of a board that went
 *     away without a word refuses the first request (main/net_wifi.c).
 *   - It does not hold. LISTEN_DROPS losses while the station listened that
 *     far apart, each within LISTEN_STABLE_S of the one before. A loss is a
 *     link that ended, or a beacon timeout (the link may survive one);
 *     the disconnection of a link whose timeout was counted is not counted
 *     again. One alone is an access point restarted, or a walk out of
 *     range, and so is one a night. A key renewal that fails every hour or
 *     two is three in a row.
 *
 * Wrong either way costs little: a link that keeps dropping is rejoined each
 * time, and a network given up on without cause has the station listen as
 * often as it did before any of this. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LISTEN_SAFE 3 /* what ESP-IDF says by itself, and what this firmware said before */
#define LISTEN_FAILS 3
#define LISTEN_DROPS 3
#define LISTEN_STABLE_S (6 * 3600)

/* Why an attempt to join ended without an address, from ESP-IDF's reason
 * (wifi_err_reason_t, as a number: the ones named in listen.c are asserted
 * against ESP-IDF's in main/net_wifi.c). */
typedef enum {
    LISTEN_WHY_ABSENT, /* no access point of that name: nobody was asked */
    LISTEN_WHY_KEY,    /* the key exchange failed: a wrong password, on credentials that never worked */
    LISTEN_WHY_OTHER,  /* refused, not answered, sent away */
} listen_why_t;
listen_why_t listen_why(unsigned reason);

/* Zeroed: nothing is known of any network. */
typedef struct {
    bool safe;       /* given up: LISTEN_SAFE from here on */
    bool trying;     /* the next association says LISTEN_SAFE, to see whether that gets in */
    bool worked;     /* these credentials have had an address */
    bool timed_out;  /* this link's beacon timeout was counted: its disconnection is the same loss */
    uint8_t fails;   /* attempts in a row without an address, the long number said */
    uint8_t drops;   /* losses while listening that far apart, each soon after the last */
    uint32_t lost_s; /* when the last of those was */
    uint32_t key;    /* the credentials all of this is about */
} listen_t;

/* The credentials the next association uses. Other ones than the record is
 * about: it is zeroed, and true. */
bool listen_credentials(listen_t *l, const char *ssid, const char *password);

/* What to tell the access point at the next association. `want`: the number
 * the quiet is to listen at; under 2 the quiet listens to every beacon.
 * `saver`: Battery saver is on, so there can be a quiet. */
unsigned listen_announce(const listen_t *l, unsigned want, bool saver);

typedef enum {
    LISTEN_AS_BEFORE,
    LISTEN_TRY_SAFE,   /* the next attempt says LISTEN_SAFE, to see */
    LISTEN_TRY_LONG,   /* that fared no better: the long number again */
    LISTEN_GIVEN_UP,   /* LISTEN_SAFE from here on */
} listen_act_t;

/* An attempt that said `said` ended without an address, for ESP-IDF's
 * `reason`. Not the station's own leaving. */
listen_act_t listen_failed(listen_t *l, unsigned said, unsigned reason);

/* The station has an address. */
listen_act_t listen_joined(listen_t *l);

/* A link that said `said` and had an address ended (`timeout` false), or
 * went without a beacon for the driver's timeout (true). `listening`: the
 * station listened that far apart at the time (the quiet), not to every
 * beacon. now_s: seconds since the start. Not the station's own leaving.
 * True if this gives the long number up. */
bool listen_lost(listen_t *l, unsigned said, bool listening, bool timeout, uint32_t now_s);

/* Whether to leave the network and join it again, for the number: the link
 * said `said`, an association now would say `to_say`, and the station
 * listens by that number at this moment (`listening`: so it is quiet: the
 * screen is dark, no upload runs and nobody is at the settings page, and a
 * few seconds without the network cost nothing). Not at the moment Battery
 * saver is switched on: somebody is at the device then, or at the settings
 * page, whose answer would be lost. */
bool listen_rejoin(unsigned said, unsigned to_say, bool linked, bool listening);
