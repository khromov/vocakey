/* The VocaKey server: the free transcription service at vocakey.dev, OpenAI-compatible, with no account and no API
 * key of the person's own. It is what a device uses until it is given another (main/config_store.h's default
 * endpoint is VKSERVER_URL), and what "Use VocaKey server" on the settings page sets a profile to: such a profile is
 * simply one whose endpoint is VKSERVER_URL, with nothing more stored. What the firmware has to know of it is here,
 * pure, so that the host tests hold it:
 *
 *  - which endpoint is its, to the letter (vkserver_is()): the screens then say "VocaKey server" rather than its
 *    host (core/sttprof.c);
 *  - which requests go to it, by their host (vkserver_host()), however the rest of the endpoint is spelled. All
 *    that follows goes by the host, so that no slip in a path, a port or a capital letter gets around it;
 *  - that a profile's own API key never goes to it. The settings page deletes a profile's key when it switches the
 *    profile to the VocaKey server, but a key can be stored beside that endpoint all the same: by a settings file,
 *    or by that address typed into "Use my server". So the request itself never takes the profile's key for that
 *    host (main/stt_client.c);
 *  - that its certificate is always checked. "Accept any certificate" is for a server of the person's own, and the
 *    settings page has no such switch for this one, but it can be stored beside that endpoint as a key can
 *    (vkserver_any_cert());
 *  - what its refusals say on the screen, which is not what another service's do: it has no accounts
 *    (sttresp_refusal() in core/sttresp.h);
 *  - the key the firmware itself shows that server, the same in every device: VKSERVER_KEY_B64, below. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define VKSERVER_HOST "vocakey.dev"
#define VKSERVER_URL  "https://" VKSERVER_HOST "/v1/audio/transcriptions"
/* What the screens call a profile there that has no name of its own. */
#define VKSERVER_NAME "VocaKey server"

/* The firmware's built-in key for the VocaKey server, in base64. It is no secret: this source is public and the
 * firmware anyone's to download. It is a speed bump, which keeps scanners and casual reuse of the address out, and
 * the server answers 401 without it. It is in base64 only so that the key itself is in plain sight nowhere: never
 * write it out decoded, not in code, a test, a comment, a document or a commit message. It is never stored in NVS,
 * shown on the settings page or written to a settings file. Changing it cuts off every firmware built before the
 * change, whose requests the server then refuses (the device says "Update the firmware"). */
#define VKSERVER_KEY_B64 "YmUtZ2VudGxlLWl0cy1mcmVl"
/* Room for the decoded key and its terminator. */
#define VKSERVER_KEY_CAP ((sizeof(VKSERVER_KEY_B64) - 1) / 4 * 3 + 1)

/* Whether an endpoint is the VocaKey server's: VKSERVER_URL, to the letter, as the settings page writes it. Only
 * what a profile is called goes by this (core/sttprof.c, and "Use VocaKey server" on the page). */
bool vkserver_is(const char *url);

/* Whether an endpoint is at the VocaKey server's host, whatever its scheme, port and path, and however the host is
 * spelled (upper case, a dot at its end, a "user@" before it). A request there carries the built-in key and never
 * the profile's own, its certificate is checked, and its refusals are read as that server's. Wider than
 * vkserver_is() on purpose: a profile's key must not reach that host by a slip in the path either. */
bool vkserver_host(const char *url);

/* Whether an endpoint is at `host` (lower case, no dot at its end), as vkserver_host() tells it for the VocaKey
 * server's: what other rules about a service by its host go by (core/sttfmt.h). */
bool vkserver_host_is(const char *url, const char *host);

/* Whether "Accept any certificate" holds for a profile: `on`, what the profile has, but never for an endpoint at
 * the VocaKey server's host. What is stored, what is read back and shown, and the request itself each go through
 * this (main/config_store.c, main/stt_client.c): a switch left on beside that endpoint, by whatever wrote it, would
 * otherwise send recordings to whoever answers in that server's place. */
bool vkserver_any_cert(const char *url, bool on);

/* The built-in key, decoded into out as a string: its length, or 0 with out empty when it does not fit in cap
 * (VKSERVER_KEY_CAP holds it). The caller wipes out once the key has been used. */
size_t vkserver_key(char *out, size_t cap);

/* Base64 (RFC 4648, the standard alphabet, padded with '=') of `b64` into out, with a terminator after it: the
 * number of bytes decoded, or -1 with out empty for anything that is not base64 as its encoder writes it (a
 * character outside the alphabet, a length that is not a multiple of four, padding anywhere but at the end, bits
 * left over) or that does not fit, terminator included, in cap. What vkserver_key() decodes with; here for the host
 * tests, which try it on other text than the key. */
int vkserver_b64_decode(const char *b64, char *out, size_t cap);
