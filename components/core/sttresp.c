#include "core/sttresp.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    const char *p, *end;
} cursor_t;

#define MAX_DEPTH 32 /* nesting a hostile body may use before we give up */

static void spaces(cursor_t *c)
{
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r')) {
        c->p++;
    }
}

static bool hex4(const char *p, const char *end, uint32_t *v)
{
    if (end - p < 4) {
        return false;
    }
    *v = 0;
    for (int i = 0; i < 4; i++) {
        const char h = p[i];
        const int d  = h >= '0' && h <= '9' ? h - '0'
                     : h >= 'a' && h <= 'f' ? h - 'a' + 10
                     : h >= 'A' && h <= 'F' ? h - 'A' + 10
                                            : -1;
        if (d < 0) {
            return false;
        }
        *v = *v << 4 | (uint32_t)d;
    }
    return true;
}

static size_t utf8(uint32_t cp, char *b)
{
    if (cp < 0x80) {
        b[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        b[0] = (char)(0xC0 | cp >> 6);
        b[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        b[0] = (char)(0xE0 | cp >> 12);
        b[1] = (char)(0x80 | (cp >> 6 & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    b[0] = (char)(0xF0 | cp >> 18);
    b[1] = (char)(0x80 | (cp >> 12 & 0x3F));
    b[2] = (char)(0x80 | (cp >> 6 & 0x3F));
    b[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* The JSON string at c->p (its opening quote), decoded into out (or only
 * skipped, with out NULL). Characters that do not fit in cap - 1 bytes are
 * dropped whole, but the string is still read to its end. Returns the length
 * written, or -1 if it is not a valid string; *whole (if not NULL) gets the
 * length it would have had with room enough, so a caller can tell a key cut
 * down to "text" from "text" itself. The write position never passes the read
 * position, which is what makes out == body safe. */
static int string(cursor_t *c, char *out, size_t cap, size_t *whole)
{
    if (c->p >= c->end || *c->p != '"') {
        return -1;
    }
    c->p++;
    size_t n  = 0, all = 0;
    bool full = false;
    while (c->p < c->end) {
        const unsigned char ch = (unsigned char)*c->p++;
        char b[4];
        size_t len;
        if (ch == '"') {
            if (out != NULL) {
                out[n] = '\0';
            }
            if (whole != NULL) {
                *whole = all;
            }
            return (int)n;
        }
        if (ch < 0x20) {
            return -1; /* JSON escapes control characters */
        }
        if (ch == '\\') {
            if (c->p >= c->end) {
                return -1;
            }
            const char e = *c->p++;
            uint32_t cp;
            switch (e) {
            case '"': case '\\': case '/': b[0] = e; len = 1; break;
            case 'b': b[0] = '\b'; len = 1; break;
            case 'f': b[0] = '\f'; len = 1; break;
            case 'n': b[0] = '\n'; len = 1; break;
            case 'r': b[0] = '\r'; len = 1; break;
            case 't': b[0] = '\t'; len = 1; break;
            case 'u':
                if (!hex4(c->p, c->end, &cp)) {
                    return -1;
                }
                c->p += 4;
                if (cp >= 0xD800 && cp < 0xDC00) {
                    /* A high surrogate needs its low half, as the next \\u. */
                    uint32_t lo;
                    if (c->end - c->p >= 6 && c->p[0] == '\\' && c->p[1] == 'u' &&
                        hex4(c->p + 2, c->end, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                        c->p += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else {
                        cp = 0xFFFD;
                    }
                } else if (cp >= 0xDC00 && cp < 0xE000) {
                    cp = 0xFFFD; /* a low half on its own */
                }
                /* A NUL would end the transcript for everything after this
                 * (textnorm, the keyboard): drop it. */
                len = cp == 0 ? 0 : utf8(cp, b);
                break;
            default:
                return -1;
            }
        } else {
            /* Raw UTF-8: take the whole character, so a cut never splits one.
             * Only continuation bytes join it, so a broken sequence cannot
             * swallow the closing quote. */
            const size_t want = ch >= 0xF0 ? 4 : ch >= 0xE0 ? 3 : ch >= 0xC0 ? 2 : 1;
            b[0]              = (char)ch;
            len               = 1;
            while (len < want && c->p < c->end && ((unsigned char)*c->p & 0xC0) == 0x80) {
                b[len++] = *c->p++;
            }
        }
        all += len;
        if (out != NULL && !full) {
            if (n + len < cap) {
                memcpy(out + n, b, len);
                n += len;
            } else {
                full = true;
            }
        }
    }
    return -1; /* no closing quote */
}

static bool literal_char(char ch)
{
    return (ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == '.' || ch == 'e' ||
           ch == 'E' || (ch >= 'a' && ch <= 'z');
}

/* Any JSON value: a string, a number, true/false/null, or an object or array
 * (recursively, up to MAX_DEPTH). */
static bool skip_value(cursor_t *c, int depth)
{
    spaces(c);
    if (c->p >= c->end) {
        return false;
    }
    const char open = *c->p;
    if (open == '"') {
        return string(c, NULL, 0, NULL) >= 0;
    }
    if (open == '{' || open == '[') {
        if (depth >= MAX_DEPTH) {
            return false;
        }
        const char close = open == '{' ? '}' : ']';
        c->p++;
        spaces(c);
        if (c->p < c->end && *c->p == close) {
            c->p++;
            return true;
        }
        for (;;) {
            if (open == '{') {
                spaces(c);
                if (string(c, NULL, 0, NULL) < 0) {
                    return false;
                }
                spaces(c);
                if (c->p >= c->end || *c->p++ != ':') {
                    return false;
                }
            }
            if (!skip_value(c, depth + 1)) {
                return false;
            }
            spaces(c);
            if (c->p >= c->end) {
                return false;
            }
            const char sep = *c->p++;
            if (sep == close) {
                return true;
            }
            if (sep != ',') {
                return false;
            }
        }
    }
    const char *start = c->p;
    while (c->p < c->end && literal_char(*c->p)) {
        c->p++;
    }
    return c->p > start;
}

int sttresp_text(const char *body, size_t len, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return -1;
    }
    if (body == NULL) {
        len = 0;
    }
    cursor_t c = {body, body + len};
    spaces(&c);
    if (c.p >= c.end || *c.p != '{') {
        /* Not JSON: the server answered with the plain transcript. Cut at a
         * character boundary, not inside one. */
        size_t n = len < cap - 1 ? len : cap - 1;
        while (n > 0 && n < len && ((unsigned char)body[n] & 0xC0) == 0x80) {
            n--;
        }
        if (n > 0) {
            memmove(out, body, n); /* not with a NULL body, even for 0 bytes */
        }
        out[n] = '\0';
        return (int)n;
    }
    c.p++;
    spaces(&c);
    if (c.p < c.end && *c.p == '}') {
        out[0] = '\0';
        return -1;
    }
    for (;;) {
        char key[8];
        size_t whole = 0;
        spaces(&c);
        const int klen = string(&c, key, sizeof(key), &whole);
        spaces(&c);
        if (klen < 0 || c.p >= c.end || *c.p++ != ':') {
            break;
        }
        spaces(&c);
        if (klen == 4 && whole == 4 && memcmp(key, "text", 4) == 0 && c.p < c.end && *c.p == '"') {
            const int n = string(&c, out, cap, NULL);
            if (n >= 0) {
                return n;
            }
            break;
        }
        if (!skip_value(&c, 0)) {
            break;
        }
        spaces(&c);
        if (c.p >= c.end || *c.p++ != ',') {
            break; /* the end of the object, without a "text" */
        }
    }
    out[0] = '\0';
    return -1;
}
