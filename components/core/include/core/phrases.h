/* Phrases: up to PHRASES_MAX fixed texts, written on the settings page and
 * picked from the device's Phrases screen, which types one and then strikes
 * the Send key. They share one space, PHRASES_BYTES_MAX bytes: one long
 * phrase, ten short ones, anything between.
 *
 * The form fields are untrusted input like the rest of the settings page
 * (core/formdec.h). Pure; no allocation. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "core/keymap.h"

#define PHRASES_MAX 10
/* The space the phrases share: their bytes of UTF-8, and one more between
 * each two, since the list is stored as one value, the phrases joined by
 * '\n' (which none of them holds). About 4,000 letters of English, 2,000 of
 * Cyrillic or accented ones. It is what the device's settings storage can
 * spare: 24 KB, shared with Wi-Fi, the radio's calibration and the Bluetooth
 * pairings, where a save holds the old list and the new one for a moment,
 * and some is kept for settings to come. The settings page's fields have it
 * as their maxlength (frontend/ reads it from here when the page is built),
 * and the page's bar shows how much of it is used. */
#define PHRASES_BYTES_MAX 4000

/* A list, as it is stored. */
typedef struct {
    int count;  /* phrases in it, none of them empty */
    size_t len; /* bytes of blob in use: at most PHRASES_BYTES_MAX */
    char blob[PHRASES_BYTES_MAX + 1]; /* the phrases joined by '\n', NUL-terminated */
} phrases_t;

enum {
    PHRASES_OK       = 0,
    PHRASES_ABSENT   = -1, /* not one phNN field: a page from firmware that had no phrases */
    PHRASES_TOO_LONG = -2, /* together they do not fit, or a field could not be read */
};

/* The phrases in a settings-page form body: fields ph0 .. ph(PHRASES_MAX-1),
 * each URL-decoded and tidied as a transcript is (textnorm_clean(): ends
 * trimmed, whitespace runs one space, control characters and broken UTF-8
 * gone, so a phrase cannot press Enter halfway), the empty ones dropped and
 * the rest kept in their order. `raw` is room to decode one field in: with
 * raw_cap PHRASES_BYTES_MAX + 1, any field that could fit does. *need: the
 * bytes the list takes, as PHRASES_BYTES_MAX counts them, also when that is
 * too many; 0 when a field could not be read at all (longer than raw, or a
 * broken escape). Returns PHRASES_OK, PHRASES_ABSENT or PHRASES_TOO_LONG; on
 * anything but PHRASES_OK the list is empty. */
int phrases_from_form(const char *body, size_t body_len, phrases_t *out, char *raw, size_t raw_cap,
                      size_t *need);

/* Appends `text` (len bytes, any '\n' in it made a space) to the list. Nothing
 * to do for an empty one; false if the list is full or the space would be
 * exceeded, and then nothing changes. */
bool phrases_add(phrases_t *p, const char *text, size_t len);

/* Phrase k of the list: where it starts in p->blob, and its length (it ends
 * at a '\n' or the end, not at a NUL). False past the end. */
bool phrases_get(const phrases_t *p, int k, const char **text, size_t *len);

/* The start of `s` for a list on a small screen: `s` itself if it fits in
 * `cap` bytes, terminator included, and otherwise as much of it as fits ahead
 * of a trailing "…" -- cut between two characters, never inside one, and
 * without the spaces before the cut. The screen narrows it further to the
 * pixels it has. Returns the length written. */
size_t phrase_preview(const char *s, char *out, size_t cap);

/* True if `layout` can type every character of `s` (UTF-8): exactly, or as
 * its bare letter (typeplan_char()'s fallback, as a dictation gets). False if
 * any would be left out -- an emoji, a Cyrillic letter on a Latin layout --
 * since a phrase is sent the moment it is typed, with no look at it first. */
bool phrase_typeable(const keymap_layout_t *layout, const char *s);
