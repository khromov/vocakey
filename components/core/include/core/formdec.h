/* application/x-www-form-urlencoded field extraction.
 *
 * This parses attacker-adjacent input: whatever a browser (or anything else on
 * the setup access point) POSTs at us. It is pure, so every malformed body we
 * can think of gets a test rather than a field trial. */
#pragma once

#include <stddef.h>

enum {
    FORMDEC_NOT_FOUND = -1,
    FORMDEC_BAD       = -2, /* malformed escape, a NUL (%00), or the value does not fit */
};

/* Find `name` in `body` and URL-decode its value into `out`.
 *
 * `name` is matched exactly against a whole key, so asking for "pass" never
 * matches a field called "password".
 *
 * Returns the decoded length (>= 0, always NUL-terminated), FORMDEC_NOT_FOUND,
 * or FORMDEC_BAD. On any negative return, out[0] is set to '\0'. */
int form_get(const char *body, size_t body_len, const char *name, char *out, size_t out_cap);

/* A whole number: `name`'s value, decimal digits only (no sign, no space, no
 * more than five of them), at most `max`. Returns 0 with the number in *out,
 * FORMDEC_NOT_FOUND, or FORMDEC_BAD for anything else (empty, any other
 * character, over max); *out is set only on 0. */
int form_get_uint(const char *body, size_t body_len, const char *name, unsigned max, unsigned *out);
