#include "core/vkserver.h"

#include <stddef.h>
#include <string.h>

bool vkserver_is(const char *url)
{
    return strcmp(url, VKSERVER_URL) == 0;
}

/* ASCII only, and no <strings.h>: glibc hides strncasecmp() under -std=c11. */
static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

bool vkserver_host(const char *url)
{
    return vkserver_host_is(url, VKSERVER_HOST);
}

bool vkserver_host_is(const char *url, const char *host)
{
    /* The authority: after the scheme, if there is one, up to the path, the query or the fragment. A "://" further
     * on (in a query, say) is no scheme. */
    const char *s = url;
    const size_t scheme = strspn(url, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.");
    if (strncmp(url + scheme, "://", 3) == 0) {
        s = url + scheme + 3;
    }
    size_t n = strcspn(s, "/?#");
    /* The host in it: after any "user@", before any ":port". */
    for (size_t i = n; i > 0; i--) {
        if (s[i - 1] == '@') {
            s += i;
            n -= i;
            break;
        }
    }
    size_t h = 0;
    while (h < n && s[h] != ':') {
        h++;
    }
    /* "vocakey.dev." is the same host as "vocakey.dev", spelled in full */
    if (h > 0 && s[h - 1] == '.') {
        h--;
    }
    if (h != strlen(host)) {
        return false;
    }
    for (size_t i = 0; i < h; i++) {
        if (lower(s[i]) != host[i]) {
            return false;
        }
    }
    return true;
}

bool vkserver_any_cert(const char *url, bool on)
{
    return on && !vkserver_host(url);
}

/* A character of the base64 alphabet as its six bits, or -1. */
static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

int vkserver_b64_decode(const char *b64, char *out, size_t cap)
{
    if (cap == 0) {
        return -1;
    }
    const size_t len = strlen(b64);
    size_t n = 0;
    bool ok = len % 4 == 0;
    for (size_t i = 0; ok && i < len; i += 4) {
        /* Four characters are three bytes; the last four may end in one '=' (two bytes) or two (one byte). */
        const bool last = i + 4 == len;
        const int pad = last && b64[i + 3] == '=' ? (b64[i + 2] == '=' ? 2 : 1) : 0;
        unsigned bits = 0;
        for (int j = 0; j < 4; j++) {
            const int v = j < 4 - pad ? b64_value(b64[i + j]) : 0;
            ok = ok && v >= 0;
            bits = bits << 6 | (unsigned)(v >= 0 ? v : 0);
        }
        const size_t bytes = (size_t)(3 - pad);
        /* The bits a padded group does not use are zero, as an encoder leaves them; and the bytes fit, with the
         * terminator after them */
        ok = ok && (bits & (pad == 2 ? 0xffffu : pad == 1 ? 0xffu : 0u)) == 0 && n + bytes < cap;
        for (size_t k = 0; ok && k < bytes; k++) {
            out[n++] = (char)(bits >> (16 - 8 * k) & 0xffu);
        }
    }
    if (!ok) {
        memset(out, 0, n); /* nothing of a text that was refused */
        n = 0;
    }
    out[n] = '\0';
    return ok ? (int)n : -1;
}

size_t vkserver_key(char *out, size_t cap)
{
    const int n = vkserver_b64_decode(VKSERVER_KEY_B64, out, cap);
    return n > 0 ? (size_t)n : 0;
}
