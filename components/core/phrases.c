#include "core/phrases.h"

#include <stdio.h>
#include <string.h>

#include "core/formdec.h"
#include "core/textnorm.h"
#include "core/typeplan.h"

int phrases_from_form(const char *body, size_t body_len, phrases_t *out)
{
    memset(out, 0, sizeof(*out));
    char name[8];
    char raw[PHRASE_CAP];
    int seen = 0;
    for (int i = 0; i < PHRASES_MAX; i++) {
        snprintf(name, sizeof(name), "ph%d", i);
        const int n = form_get(body, body_len, name, raw, sizeof(raw));
        if (n == FORMDEC_NOT_FOUND) {
            continue;
        }
        seen = 1;
        if (n < 0) {
            memset(out, 0, sizeof(*out));
            return i + 1;
        }
        /* Cleaning only ever drops bytes, so it fits where the raw value did. */
        char *dst = out->text[out->count];
        textnorm_clean(raw, (size_t)n, dst, PHRASE_CAP);
        if (dst[0] != '\0') {
            out->count++;
        }
    }
    return seen ? PHRASES_OK : PHRASES_ABSENT;
}

size_t phrase_preview(const char *s, char *out, size_t cap)
{
    static const char ELLIPSIS[] = "\xe2\x80\xa6"; /* U+2026, three bytes */
    const size_t el = sizeof(ELLIPSIS) - 1;
    if (cap == 0) {
        return 0;
    }
    const size_t len = s != NULL ? strlen(s) : 0;
    if (len < cap) {
        memcpy(out, s != NULL ? s : "", len + 1);
        return len;
    }
    if (cap <= el) {
        out[0] = '\0';
        return 0;
    }
    /* The most bytes that leave room for the ellipsis and the terminator, then
     * back to the start of the character there (a UTF-8 continuation byte is
     * 10xxxxxx), then back over the spaces before it. */
    size_t n = cap - el - 1;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) {
        n--;
    }
    while (n > 0 && s[n - 1] == ' ') {
        n--;
    }
    memcpy(out, s, n);
    memcpy(out + n, ELLIPSIS, el + 1);
    return n + el;
}

bool phrase_typeable(const keymap_layout_t *layout, const char *s)
{
    const size_t len = s != NULL ? strlen(s) : 0;
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        const size_t used = utf8_next(s + i, len - i, &cp);
        if (used == 0) {
            break;
        }
        i += used;
        hid_frames_t plan;
        if (typeplan_char(layout, cp, &plan) == KEYMAP_SKIPPED) {
            return false;
        }
    }
    return true;
}
