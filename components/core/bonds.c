#include "core/bonds.h"

#include <string.h>

/* "b1", the address, two key sets (128 digits and 7 dashes each), the
 * subscriptions (11 characters each, and the '_' between), the features, and
 * a '.' between each two. */
_Static_assert(BOND_TEXT_LEN == 2 + 1 + 13 + 1 + 135 + 1 + 135 + 1 + (BOND_CCCDS_MAX * 12 - 1) + 1 + 2,
               "BOND_TEXT_LEN is the longest line");

static const char HEX[] = "0123456789abcdef";

static bool zero(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (b[i] != 0) {
            return false;
        }
    }
    return true;
}

/* An identity address: public, or random static (the two top bits set); never
 * all zeros or all ones. */
static bool addr_valid(const bond_addr_t *a)
{
    if (a->type != BOND_ADDR_PUBLIC && a->type != BOND_ADDR_RANDOM) {
        return false;
    }
    bool ones = true;
    for (int i = 0; i < 6; i++) {
        ones = ones && a->val[i] == 0xFF;
    }
    if (ones || zero(a->val, 6)) {
        return false;
    }
    return a->type == BOND_ADDR_PUBLIC || (a->val[5] & 0xC0) == 0xC0;
}

/* As the security manager stores a key set (ble_sm_fill_store_value): the
 * LTK's size, EDIV, Rand and the authenticated and Secure Connections flags
 * only with an LTK, the signing counter only with a CSRK, and a missing key
 * all zeros. */
static bool keys_valid(const bond_keys_t *k, bool need_ltk)
{
    /* Ours always hold the LTK (need_ltk, below). The computer's may hold no
     * key at all: one that paired the legacy way may hand over none, and
     * NimBLE stores its (empty) record all the same. */
    if ((k->flags & ~BOND_F_ALL) != 0) {
        return false;
    }
    if (k->flags & BOND_F_LTK) {
        if (k->key_size < 7 || k->key_size > 16) {
            return false;
        }
    } else if (need_ltk || k->key_size != 0 || k->ediv != 0 || k->rand != 0 || !zero(k->ltk, 16) ||
               (k->flags & (BOND_F_AUTH | BOND_F_SC)) != 0) {
        return false;
    }
    if (!(k->flags & BOND_F_IRK) && !zero(k->irk, 16)) {
        return false;
    }
    if (!(k->flags & BOND_F_CSRK) && (!zero(k->csrk, 16) || k->sign_counter != 0)) {
        return false;
    }
    return true;
}

bool bond_valid(const bond_t *b)
{
    if (!addr_valid(&b->peer) || !keys_valid(&b->ours, true) || !keys_valid(&b->theirs, false)) {
        return false;
    }
    if (b->n_cccds < 0 || b->n_cccds > BOND_CCCDS_MAX) {
        return false;
    }
    for (int i = 0; i < b->n_cccds; i++) {
        const bond_cccd_t *c = &b->cccds[i];
        if (c->handle == 0 || c->flags == 0 || c->flags > 3 || c->value_changed > 1) {
            return false;
        }
        for (int j = 0; j < i; j++) {
            if (b->cccds[j].handle == c->handle) {
                return false;
            }
        }
    }
    /* Three features are defined: robust caching, enhanced ATT, multiple
     * handle value notifications. */
    return b->has_csfc ? b->csfc <= 0x07 : b->csfc == 0;
}

/* ------------------------------------------------------------- writing */

static char *put_bytes(char *p, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        *p++ = HEX[b[i] >> 4];
        *p++ = HEX[b[i] & 15];
    }
    return p;
}

/* v as `digits` hex digits, most significant first. */
static char *put_num(char *p, uint64_t v, int digits)
{
    for (int i = digits - 1; i >= 0; i--) {
        *p++ = HEX[(v >> (4 * i)) & 15];
    }
    return p;
}

static char *put_keys(char *p, const bond_keys_t *k)
{
    p = put_num(p, k->flags, 2);
    *p++ = '-';
    p = put_num(p, k->key_size, 2);
    *p++ = '-';
    p = put_num(p, k->ediv, 4);
    *p++ = '-';
    p = put_num(p, k->rand, 16);
    *p++ = '-';
    p = put_bytes(p, k->ltk, 16);
    *p++ = '-';
    p = put_bytes(p, k->irk, 16);
    *p++ = '-';
    p = put_bytes(p, k->csrk, 16);
    *p++ = '-';
    return put_num(p, k->sign_counter, 8);
}

int bond_to_text(const bond_t *b, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return -1;
    }
    out[0] = '\0';
    if (cap < BOND_TEXT_MAX || !bond_valid(b)) {
        return -1;
    }
    char *p = out;
    *p++ = 'b';
    *p++ = '1';
    *p++ = '.';
    *p++ = b->peer.type == BOND_ADDR_RANDOM ? 'r' : 'p';
    for (int i = 5; i >= 0; i--) {
        p = put_bytes(p, &b->peer.val[i], 1);
    }
    *p++ = '.';
    p = put_keys(p, &b->ours);
    *p++ = '.';
    p = put_keys(p, &b->theirs);
    *p++ = '.';
    for (int i = 0; i < b->n_cccds; i++) {
        if (i > 0) {
            *p++ = '_';
        }
        p = put_num(p, b->cccds[i].handle, 4);
        *p++ = '-';
        p = put_num(p, b->cccds[i].flags, 4);
        *p++ = '-';
        *p++ = b->cccds[i].value_changed ? '1' : '0';
    }
    *p++ = '.';
    if (b->has_csfc) {
        p = put_num(p, b->csfc, 2);
    }
    *p = '\0';
    return (int)(p - out);
}

/* ------------------------------------------------------------- reading */

/* A cursor over the line. Once a step fails, ok stays false and every later
 * step reads nothing. */
typedef struct {
    const char *p;
    const char *end;
    bool ok;
} reader_t;

static bool more(const reader_t *r, size_t n)
{
    return r->ok && (size_t)(r->end - r->p) >= n;
}

static void lit(reader_t *r, char c)
{
    if (more(r, 1) && *r->p == c) {
        r->p++;
    } else {
        r->ok = false;
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1; /* uppercase too: one way to write each line */
}

/* Exactly `digits` lowercase hex digits, as a number. */
static uint64_t get_num(reader_t *r, int digits)
{
    if (!more(r, (size_t)digits)) {
        r->ok = false;
        return 0;
    }
    uint64_t v = 0;
    for (int i = 0; i < digits; i++) {
        const int h = hexval(r->p[i]);
        if (h < 0) {
            r->ok = false;
            return 0;
        }
        v = v << 4 | (uint64_t)h;
    }
    r->p += digits;
    return v;
}

static void get_bytes(reader_t *r, uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        b[i] = (uint8_t)get_num(r, 2);
    }
}

static void get_keys(reader_t *r, bond_keys_t *k)
{
    k->flags = (uint8_t)get_num(r, 2);
    lit(r, '-');
    k->key_size = (uint8_t)get_num(r, 2);
    lit(r, '-');
    k->ediv = (uint16_t)get_num(r, 4);
    lit(r, '-');
    k->rand = get_num(r, 16);
    lit(r, '-');
    get_bytes(r, k->ltk, 16);
    lit(r, '-');
    get_bytes(r, k->irk, 16);
    lit(r, '-');
    get_bytes(r, k->csrk, 16);
    lit(r, '-');
    k->sign_counter = (uint32_t)get_num(r, 8);
}

bool bond_from_text(const char *text, size_t len, bond_t *out)
{
    memset(out, 0, sizeof(*out));
    if (text == NULL || len > BOND_TEXT_LEN) {
        return false;
    }
    reader_t r = {.p = text, .end = text + len, .ok = true};
    lit(&r, 'b');
    lit(&r, '1');
    lit(&r, '.');
    if (more(&r, 1) && (*r.p == 'p' || *r.p == 'r')) {
        out->peer.type = *r.p++ == 'r' ? BOND_ADDR_RANDOM : BOND_ADDR_PUBLIC;
    } else {
        r.ok = false;
    }
    for (int i = 5; i >= 0; i--) {
        out->peer.val[i] = (uint8_t)get_num(&r, 2);
    }
    lit(&r, '.');
    get_keys(&r, &out->ours);
    lit(&r, '.');
    get_keys(&r, &out->theirs);
    lit(&r, '.');
    /* The subscriptions: none, or items joined by '_', up to the next '.'. */
    while (r.ok && more(&r, 1) && *r.p != '.') {
        if (out->n_cccds > 0) {
            lit(&r, '_');
        }
        if (out->n_cccds == BOND_CCCDS_MAX) {
            r.ok = false;
            break;
        }
        bond_cccd_t *c = &out->cccds[out->n_cccds++];
        c->handle = (uint16_t)get_num(&r, 4);
        lit(&r, '-');
        c->flags = (uint16_t)get_num(&r, 4);
        lit(&r, '-');
        if (more(&r, 1) && (*r.p == '0' || *r.p == '1')) {
            c->value_changed = (uint8_t)(*r.p++ - '0');
        } else {
            r.ok = false;
        }
    }
    lit(&r, '.');
    if (more(&r, 1)) {
        out->has_csfc = true;
        out->csfc = (uint8_t)get_num(&r, 2);
    }
    if (!r.ok || r.p != r.end || !bond_valid(out)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    return true;
}

/* ------------------------------------------------------------ identity */

static const char UPPER[] = "0123456789ABCDEF";

int bond_id_to_text(const bond_addr_t *id, char *out, size_t cap)
{
    if (out == NULL || cap < BOND_ID_TEXT_MAX) {
        if (out != NULL && cap > 0) {
            out[0] = '\0';
        }
        return -1;
    }
    char *p = out;
    memcpy(p, id->type == BOND_ADDR_RANDOM ? "random " : "public ", 7);
    p += 7;
    for (int i = 5; i >= 0; i--) {
        *p++ = UPPER[id->val[i] >> 4];
        *p++ = UPPER[id->val[i] & 15];
        if (i > 0) {
            *p++ = ':';
        }
    }
    *p = '\0';
    return (int)(p - out);
}

bool bond_id_from_text(const char *text, size_t len, bond_addr_t *out)
{
    memset(out, 0, sizeof(*out));
    if (text == NULL || len != BOND_ID_TEXT_MAX - 1) {
        return false;
    }
    if (memcmp(text, "public ", 7) == 0) {
        out->type = BOND_ADDR_PUBLIC;
    } else if (memcmp(text, "random ", 7) == 0) {
        out->type = BOND_ADDR_RANDOM;
    } else {
        return false;
    }
    for (int k = 0; k < 6; k++) {
        const char *at = text + 7 + 3 * k;
        const char *hi = strchr(UPPER, at[0]);
        const char *lo = strchr(UPPER, at[1]);
        if (at[0] == '\0' || at[1] == '\0' || hi == NULL || lo == NULL || (k < 5 && at[2] != ':')) {
            memset(out, 0, sizeof(*out));
            return false;
        }
        out->val[5 - k] = (uint8_t)((hi - UPPER) << 4 | (lo - UPPER));
    }
    if (!addr_valid(out)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    return true;
}

bool bond_addr_equal(const bond_addr_t *a, const bond_addr_t *b)
{
    return a->type == b->type && memcmp(a->val, b->val, 6) == 0;
}
