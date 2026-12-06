/* Phrases: up to PHRASES_MAX fixed texts, written on the settings page and
 * picked from the device's Phrases screen, which types one and then strikes
 * the Send key.
 *
 * The form fields are untrusted input like the rest of the settings page
 * (core/formdec.h). Pure; no allocation. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "core/keymap.h"

#define PHRASES_MAX 10
/* The settings page lets this many characters into a field (its inputs'
 * maxlength, tools/portal/form.html). */
#define PHRASE_MAX_CHARS 200
/* A phrase's bytes with its terminator: room for PHRASE_MAX_CHARS of the
 * two-byte letters (accented Latin, Cyrillic) that a typed phrase can be made
 * of. A field of letters longer than that is refused, never cut. */
#define PHRASE_CAP 401

typedef struct {
    int count; /* the first `count` of text[] are phrases, none of them empty */
    char text[PHRASES_MAX][PHRASE_CAP];
} phrases_t;

enum {
    PHRASES_OK     = 0,
    PHRASES_ABSENT = -1, /* not one phNN field: a page from firmware that had no phrases */
};

/* The phrases in a settings-page form body: fields ph0 .. ph(PHRASES_MAX-1),
 * each URL-decoded and tidied as a transcript is (textnorm_clean(): ends
 * trimmed, whitespace runs one space, control characters and broken UTF-8
 * gone, so a phrase cannot press Enter halfway), the empty ones dropped and
 * the rest kept in their order. Returns PHRASES_OK, PHRASES_ABSENT, or the
 * number (1-based) of the first field that is malformed or longer than
 * PHRASE_CAP - 1 bytes; on anything but PHRASES_OK, out->count is 0. */
int phrases_from_form(const char *body, size_t body_len, phrases_t *out);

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
