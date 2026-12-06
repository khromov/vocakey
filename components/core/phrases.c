#include "core/phrases.h"

#include <stdio.h>
#include <string.h>

#include "core/formdec.h"
#include "core/textnorm.h"
#include "core/typeplan.h"

int phrases_from_form(const char *body, size_t body_len, phrases_t *out, char *raw, size_t raw_cap,
                      size_t *need)
{
    out->count = 0, out->len = 0, out->blob[0] = '\0';
    size_t total = 0;
    int seen = 0, n = 0, unread = 0;
    char name[8];
    for (int i = 0; i < PHRASES_MAX; i++) {
        snprintf(name, sizeof(name), "ph%d", i);
        const int got = form_get(body, body_len, name, raw, raw_cap);
        if (got == FORMDEC_NOT_FOUND) {
            continue;
        }
        seen = 1;
        if (got < 0) {
            unread = 1;
            continue;
        }
        /* In place: cleaning never writes ahead of where it reads. */
        const size_t m = textnorm_clean(raw, (size_t)got, raw, raw_cap);
        if (m == 0) {
            continue;
        }
        total += (n++ ? 1 : 0) + m;
        if (!unread && total <= PHRASES_BYTES_MAX) {
            (void)phrases_add(out, raw, m);
        }
    }
    *need = unread ? 0 : total;
    if (!seen) {
        return PHRASES_ABSENT;
    }
    if (unread || total > PHRASES_BYTES_MAX) {
        out->count = 0, out->len = 0, out->blob[0] = '\0';
        return PHRASES_TOO_LONG;
    }
    return PHRASES_OK;
}

bool phrases_add(phrases_t *p, const char *text, size_t len)
{
    if (len == 0) {
        return true;
    }
    const size_t sep = p->count > 0 ? 1 : 0;
    if (p->count >= PHRASES_MAX || p->len + sep + len > PHRASES_BYTES_MAX) {
        return false;
    }
    if (sep) {
        p->blob[p->len++] = '\n';
    }
    for (size_t i = 0; i < len; i++) {
        p->blob[p->len++] = text[i] == '\n' ? ' ' : text[i];
    }
    p->blob[p->len] = '\0';
    p->count++;
    return true;
}

bool phrases_get(const phrases_t *p, int k, const char **text, size_t *len)
{
    if (k < 0 || k >= p->count) {
        return false;
    }
    const char *at = p->blob, *end = p->blob + p->len;
    for (int i = 0; i < k; i++) {
        const char *nl = memchr(at, '\n', (size_t)(end - at));
        if (nl == NULL) {
            return false;
        }
        at = nl + 1;
    }
    const char *nl = memchr(at, '\n', (size_t)(end - at));
    *text = at;
    *len  = (size_t)((nl != NULL ? nl : end) - at);
    return true;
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
