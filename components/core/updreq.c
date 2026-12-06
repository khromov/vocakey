#include "core/updreq.h"

void updreq_init(updreq_t *r)
{
    r->len  = 0;
    r->skip = false;
}

/* Compared a byte at a time as it comes, so nothing is kept but how far the
 * line has matched: a line is the request or it is skipped to its end. */
bool updreq_feed(updreq_t *r, const uint8_t *data, size_t n)
{
    bool asked = false;
    for (size_t i = 0; i < n; i++) {
        const uint8_t c = data[i];
        if (c == '\r' || c == '\n') {
            if (!r->skip && r->len == UPDREQ_LEN) {
                asked = true;
            }
            updreq_init(r);
            continue;
        }
        if (r->skip) {
            continue;
        }
        if (r->len < UPDREQ_LEN && c == (uint8_t)UPDREQ_LINE[r->len]) {
            r->len++;
        } else {
            r->skip = true;
        }
    }
    return asked;
}
