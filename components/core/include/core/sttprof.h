/* Transcription profiles: up to STTPROF_COUNT services, each a whole Transcription section (endpoint, model,
 * language, API key, "Accept any certificate", and a name), one of them in use. The settings page writes them; the
 * device's Settings, Transcription picks the one in use, and so can the page. What of that is pure is here, so that
 * the host tests hold it: where each is stored, which exist, which is in use, and what the screens call each.
 *
 * Numbered from 0 here and from 1 on the screens. Profile 0 always exists: it is the single service of firmware from
 * before profiles, under the same NVS keys, so an update reads it as it was and older firmware still finds it. Any
 * other exists while it has an endpoint stored. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define STTPROF_COUNT 4

/* NVS keys of one profile (at most 15 characters each, NVS's limit). */
typedef struct {
    const char *name, *url, *model, *lang, *key, *cert;
} sttprof_keys_t;

/* Profile k's keys, k in 0..STTPROF_COUNT-1 (anything else: profile 0's). */
const sttprof_keys_t *sttprof_keys(int k);

/* Where the index of the profile in use is stored (a u8). Absent: profile 0. */
#define STTPROF_KEY_IN_USE "stt_prof"

/* Whether profile k exists: profile 0 always; another while an endpoint is stored for it, readable or not (one
 * too long for this firmware is still a profile, whose uploads are refused, not a free slot). */
bool sttprof_used(int k, const char *url, bool url_unreadable);

/* The profile in use: `stored` when it names one that exists (bit k of `used`), else 0. */
int sttprof_in_use(int stored, unsigned used);

/* The host of an endpoint: what follows its scheme, up to the first '/', port included ("api.openai.com",
 * "10.0.0.2:8000"). Empty for an empty endpoint. Cut to fit `cap`. */
void sttprof_host(const char *url, char *out, size_t cap);

/* What the screens call profile k: its name; without one (or with one of spaces only), its endpoint's host; without
 * that, "Profile N" (N = k + 1).
 * `url` is the endpoint as used, the default spelled out for profile 0. Cut to fit `cap`. */
void sttprof_title(int k, const char *name, const char *url, char *out, size_t cap);

/* A name the screens can show: on one line, so no control characters (C0, DEL). Empty is fine (no name). */
bool sttprof_name_ok(const char *name);
