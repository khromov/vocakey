/* Settings that are stored but that this firmware cannot read: a value longer than its field. An install from the
 * website keeps the settings, and with them whatever other firmware wrote under VocaKey's namespace (TapTalk's, or a
 * later VocaKey's with more room), so a value can be there that this one cannot hold. config_load()
 * (main/config_store.c) leaves such a field empty and marks it in a mask that is never stored. What follows from the
 * mask is here, pure, so that the host tests hold it:
 *
 *  - An empty field usually means the default, but an unreadable endpoint is not OpenAI's. Nothing is uploaded while
 *    the endpoint or the key is unknown, and the screen says which.
 *  - A key belongs to the endpoint it was stored with. With that endpoint unknown, the key is withheld as well: never
 *    sent, shown on the settings page or carried over to an endpoint the page names in its place.
 *  - A save leaves an unreadable value stored as it is, for the firmware that wrote it, until someone gives the field
 *    a value. */
#pragma once

#include <stdbool.h>

enum {
    CFGREAD_SSID   = 1u << 0,
    CFGREAD_PASS   = 1u << 1,
    CFGREAD_KEY    = 1u << 2,
    CFGREAD_URL    = 1u << 3,
    CFGREAD_MODEL  = 1u << 4,
    CFGREAD_LANG   = 1u << 5,
    CFGREAD_LAYOUT = 1u << 6,
    CFGREAD_NAME   = 1u << 7, /* a transcription profile's name (core/sttprof.h) */
};

/* The mask a load keeps, from the fields it could not read: the key marked too when the endpoint is (the caller
 * empties the key it did read). */
unsigned cfgread_withhold(unsigned unread);

/* Why nothing may be uploaded, as the screen says it, or NULL when the endpoint and the key are known. Without the
 * endpoint, the default would send the recordings, and the key, to OpenAI unasked. Without the key, every request
 * would fail as unauthorised. */
const char *cfgread_upload_refusal(unsigned unread);

/* A save leaves the stored value of `field` as it is: it could not be read (or was withheld) at the load, and `value`
 * is still empty, so nobody has chosen another. */
bool cfgread_save_keeps(unsigned unread, unsigned field, const char *value);

/* A save from the settings page builds its settings from the form, and keeps some as stored: `kept`, the secrets
 * whose fields came back empty. Of those, the ones that could not be read stay marked, so that the save leaves them
 * stored. The key is not one of them when the endpoint could not be read: the form always names an endpoint, and a
 * key withheld for want of its own does not go over to that one. */
unsigned cfgread_page_keeps(unsigned unread, unsigned kept);
