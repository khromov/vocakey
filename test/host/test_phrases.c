#include "core/phrases.h"
#include "test_util.h"

static phrases_t ph;
static char raw[PHRASES_BYTES_MAX + 1];
static size_t need;

/* body as a C string (no NUL inside) */
static int parse(const char *body)
{
    return phrases_from_form(body, strlen(body), &ph, raw, sizeof(raw), &need);
}

/* Phrase k of ph as a C string, for CHECK_EQ_STR */
static const char *get(int k)
{
    static char out[PHRASES_BYTES_MAX + 1];
    const char *t;
    size_t n;
    if (!phrases_get(&ph, k, &t, &n)) return "<none>";
    memcpy(out, t, n);
    out[n] = '\0';
    return out;
}

TEST_MAIN("phrases", {
    char buf[64];
    static char big[PHRASES_BYTES_MAX * 4];

    /* --- the form --- */
    /* A page from firmware without phrases sends none of the fields: that is
     * not "delete them all", and the caller keeps what is stored. */
    CHECK_EQ_INT(parse("ssid=x&pass=y&sendkey=0"), PHRASES_ABSENT);
    CHECK_EQ_INT(ph.count, 0);

    /* Every field present and empty (a page with nothing written) is a list
     * of none, which is a real answer. */
    CHECK_EQ_INT(parse("ph0=&ph1=&ph2=&ph3=&ph4=&ph5=&ph6=&ph7=&ph8=&ph9="), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 0);
    CHECK_EQ_INT((long long)ph.len, 0);
    CHECK_EQ_INT((long long)need, 0);

    /* In their order, decoded, with the gaps closed; stored as one value,
     * joined by '\n', and that byte counts toward the space. */
    CHECK_EQ_INT(parse("ssid=x&ph0=On+my+way%21&ph1=&ph2=Thanks&ph3=+++&ph4=Caf%C3%A9"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 3);
    CHECK_EQ_STR(get(0), "On my way!");
    CHECK_EQ_STR(get(1), "Thanks");
    CHECK_EQ_STR(get(2), "Caf\xc3\xa9");
    CHECK_EQ_STR(get(3), "<none>");
    CHECK_EQ_STR(ph.blob, "On my way!\nThanks\nCaf\xc3\xa9");
    CHECK_EQ_INT((long long)ph.len, 10 + 1 + 6 + 1 + 5);
    CHECK_EQ_INT((long long)need, (long long)ph.len);

    /* Tidied as a transcript is: a newline or a tab would press a key of its
     * own (Enter, Tab) in the middle of the phrase, so they are spaces (and
     * the separator stays unambiguous); runs of whitespace are one; the ends
     * are trimmed; control characters and broken UTF-8 go. */
    CHECK_EQ_INT(parse("ph0=%0D%0Aline+one%0A%0Aline%09two++%0A"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 1);
    CHECK_EQ_STR(get(0), "line one line two");
    CHECK_EQ_INT(parse("ph0=a%07b%1Bc&ph1=%FF%FE&ph2=d%C3"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 2); /* ph1 was nothing but broken bytes */
    CHECK_EQ_STR(get(0), "abc");
    CHECK_EQ_STR(get(1), "d");
    /* A NUL cannot hide the rest of a phrase from a check: the field cannot be
     * read (core/formdec.c refuses one), so the save is refused. */
    CHECK_EQ_INT(parse("ph0=ab%00cd"), PHRASES_TOO_LONG);

    /* Only ph0..ph9; a field that merely starts with a phrase's name is not
     * one, and neither is an eleventh. */
    CHECK_EQ_INT(parse("ph10=x&ph=y&ph0x=z&phrase=w"), PHRASES_ABSENT);
    CHECK_EQ_INT(parse("ph9=last&ph10=over"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 1);
    CHECK_EQ_STR(get(0), "last");

    /* --- one space, shared --- */
    /* One phrase may take all of it. */
    {
        size_t w = (size_t)snprintf(big, sizeof(big), "ph0=");
        for (int k = 0; k < PHRASES_BYTES_MAX; k++) big[w++] = (char)('a' + k % 26);
        big[w] = '\0';
        CHECK_EQ_INT(phrases_from_form(big, w, &ph, raw, sizeof(raw), &need), PHRASES_OK);
        CHECK_EQ_INT(ph.count, 1);
        CHECK_EQ_INT((long long)ph.len, PHRASES_BYTES_MAX);
        /* One byte more is refused, never cut. It does not even decode into
         * the room for one field, so how far over is not known. */
        big[w++] = 'z';
        big[w] = '\0';
        CHECK_EQ_INT(phrases_from_form(big, w, &ph, raw, sizeof(raw), &need), PHRASES_TOO_LONG);
        CHECK_EQ_INT(ph.count, 0);
        CHECK_EQ_INT((long long)need, 0);
    }
    /* Ten that fill it exactly, separators included: 10 x 391 + 9 = 3919, and
     * the last one 81 longer. */
    {
        size_t w = 0;
        for (int i = 0; i < PHRASES_MAX; i++) {
            const int n = i < PHRASES_MAX - 1 ? 391 : 391 + PHRASES_BYTES_MAX - 3919;
            w += (size_t)snprintf(big + w, sizeof(big) - w, "%sph%d=", i ? "&" : "", i);
            for (int k = 0; k < n; k++) big[w++] = (char)('a' + (i + k) % 26);
        }
        big[w] = '\0';
        CHECK_EQ_INT(phrases_from_form(big, w, &ph, raw, sizeof(raw), &need), PHRASES_OK);
        CHECK_EQ_INT(ph.count, PHRASES_MAX);
        CHECK_EQ_INT((long long)ph.len, PHRASES_BYTES_MAX);
        CHECK_EQ_INT((long long)need, PHRASES_BYTES_MAX);
        CHECK(get(9)[0] == 'j');
        /* A byte more, anywhere, is over: refused as a whole, and the page is
         * told by how much. */
        big[w++] = 'q';
        big[w] = '\0';
        CHECK_EQ_INT(phrases_from_form(big, w, &ph, raw, sizeof(raw), &need), PHRASES_TOO_LONG);
        CHECK_EQ_INT(ph.count, 0);
        CHECK_EQ_INT((long long)need, PHRASES_BYTES_MAX + 1);
    }
    /* What tidying takes away does not count: a field of 3,000 spaces and a
     * word is that word. */
    {
        size_t w = (size_t)snprintf(big, sizeof(big), "ph0=");
        for (int k = 0; k < 3000; k++) big[w++] = '+';
        w += (size_t)snprintf(big + w, sizeof(big) - w, "word&ph1=more");
        CHECK_EQ_INT(phrases_from_form(big, w, &ph, raw, sizeof(raw), &need), PHRASES_OK);
        CHECK_EQ_STR(get(0), "word");
        CHECK_EQ_INT((long long)need, 4 + 1 + 4);
    }
    /* Two-byte letters take two bytes of the space each: 2,000 of them fill
     * it. Percent escapes count as the byte they stand for. */
    {
        size_t w = (size_t)snprintf(big, sizeof(big), "ph0=");
        for (int k = 0; k < PHRASES_BYTES_MAX / 2; k++) w += (size_t)snprintf(big + w, sizeof(big) - w, "%%D0%%96");
        CHECK_EQ_INT(phrases_from_form(big, w, &ph, raw, sizeof(raw), &need), PHRASES_OK);
        CHECK_EQ_INT((long long)ph.len, PHRASES_BYTES_MAX);
        w += (size_t)snprintf(big + w, sizeof(big) - w, "&ph1=x");
        CHECK_EQ_INT(phrases_from_form(big, w, &ph, raw, sizeof(raw), &need), PHRASES_TOO_LONG);
        CHECK_EQ_INT((long long)need, PHRASES_BYTES_MAX + 2);
    }
    /* A malformed escape cannot be read: refused, extent unknown. */
    CHECK_EQ_INT(parse("ph0=fine&ph3=bad%zz"), PHRASES_TOO_LONG);
    CHECK_EQ_INT(ph.count, 0);
    CHECK_EQ_INT((long long)need, 0);
    CHECK_EQ_INT(parse("ph0=trunc%4"), PHRASES_TOO_LONG);

    /* --- adding to a list, and reading it --- */
    {
        phrases_t *p = &ph;
        p->count = 0, p->len = 0, p->blob[0] = '\0';
        CHECK(phrases_add(p, "", 0)); /* nothing to add */
        CHECK_EQ_INT(p->count, 0);
        CHECK(phrases_add(p, "one\ntwo", 7)); /* a '\n' would split it: a space */
        CHECK_EQ_STR(get(0), "one two");
        for (int i = 1; i < PHRASES_MAX; i++) CHECK(phrases_add(p, "x", 1));
        CHECK(!phrases_add(p, "y", 1)); /* ten is the most */
        CHECK_EQ_INT(p->count, PHRASES_MAX);
        CHECK_EQ_STR(get(9), "x");
        const char *t = NULL;
        size_t n = 0;
        CHECK(!phrases_get(p, -1, &t, &n));
        CHECK(!phrases_get(p, PHRASES_MAX, &t, &n));
        p->count = 0, p->len = 0, p->blob[0] = '\0';
        memset(big, 'a', PHRASES_BYTES_MAX);
        CHECK(phrases_add(p, big, PHRASES_BYTES_MAX - 2));
        CHECK(!phrases_add(p, "bc", 2)); /* 2 + the separator: one byte over */
        CHECK_EQ_INT((long long)p->len, PHRASES_BYTES_MAX - 2);
        CHECK(phrases_add(p, "b", 1));
        CHECK_EQ_INT((long long)p->len, PHRASES_BYTES_MAX);
    }

    /* --- can the layout type it --- */
    CHECK(phrase_typeable(&keymap_us, "On my way! 5 min, ok?"));
    CHECK(phrase_typeable(&keymap_us, ""));
    /* An accent the layout lacks is typed as its bare letter, as a dictation
     * is: "Cafe" is still the phrase. */
    CHECK(phrase_typeable(&keymap_us, "Caf\xc3\xa9"));
    CHECK(phrase_typeable(&keymap_de, "Gr\xc3\xbc\xc3\x9f dich"));
    /* What would be left out is not: a phrase is sent at once, and the Send
     * key after "!" alone (or after nothing) is not the phrase. */
    CHECK(!phrase_typeable(&keymap_us, "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd1\x96\xd1\x82!")); /* Привіт! */
    CHECK(!phrase_typeable(&keymap_us, "Thanks \xf0\x9f\x91\x8d"));                 /* an emoji */
    CHECK(phrase_typeable(&keymap_ua, "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd1\x96\xd1\x82!"));
    CHECK(!phrase_typeable(&keymap_ua, "Hello"));                                /* no Latin there */

    /* --- the preview --- */
    CHECK_EQ_INT(phrase_preview("Thanks", buf, sizeof(buf)), 6);
    CHECK_EQ_STR(buf, "Thanks");
    CHECK_EQ_INT(phrase_preview("", buf, sizeof(buf)), 0);
    CHECK_EQ_STR(buf, "");
    CHECK_EQ_INT(phrase_preview(NULL, buf, sizeof(buf)), 0);
    CHECK_EQ_STR(buf, "");
    /* Exactly cap - 1 bytes fits as it is; one more is cut, with the ellipsis. */
    CHECK_EQ_INT(phrase_preview("abcdefg", buf, 8), 7);
    CHECK_EQ_STR(buf, "abcdefg");
    CHECK_EQ_INT(phrase_preview("abcdefgh", buf, 8), 7);
    CHECK_EQ_STR(buf, "abcd\xe2\x80\xa6");
    /* Never inside a character: "é" is two bytes, and a cut through it would
     * leave half of one (which the screen would draw as "?"). */
    CHECK_EQ_INT(phrase_preview("abc\xc3\xa9xyz", buf, 8), 6);
    CHECK_EQ_STR(buf, "abc\xe2\x80\xa6");
    CHECK_EQ_INT(phrase_preview("ab\xc3\xa9xyzw", buf, 8), 7);
    CHECK_EQ_STR(buf, "ab\xc3\xa9\xe2\x80\xa6");
    /* Nor after a space. */
    CHECK_EQ_INT(phrase_preview("ab   cdefgh", buf, 8), 5);
    CHECK_EQ_STR(buf, "ab\xe2\x80\xa6");
    /* Too small for the ellipsis: nothing; just room for it: only it. */
    CHECK_EQ_INT(phrase_preview("abcdef", buf, 3), 0);
    CHECK_EQ_STR(buf, "");
    CHECK_EQ_INT(phrase_preview("abcdef", buf, 4), 3);
    CHECK_EQ_STR(buf, "\xe2\x80\xa6");
    CHECK_EQ_INT(phrase_preview("abcdef", buf, 5), 4);
    CHECK_EQ_STR(buf, "a\xe2\x80\xa6");
    CHECK_EQ_INT(phrase_preview("abc", buf, 0), 0);
    /* A longest phrase into the screen's 48 bytes: cut, and it says so. */
    {
        char longp[PHRASES_BYTES_MAX + 1];
        memset(longp, 'w', sizeof(longp) - 1);
        longp[sizeof(longp) - 1] = '\0';
        CHECK_EQ_INT(phrase_preview(longp, buf, 48), 47);
        CHECK(memcmp(buf + 44, "\xe2\x80\xa6", 4) == 0);
    }
})
