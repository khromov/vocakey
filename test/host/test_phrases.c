#include "core/phrases.h"
#include "test_util.h"

static phrases_t ph;

/* body as a C string (no NUL inside) */
static int parse(const char *body)
{
    return phrases_from_form(body, strlen(body), &ph);
}

TEST_MAIN("phrases", {
    char buf[64];
    char big[PHRASES_MAX * PHRASE_CAP * 3 + 256];

    /* --- the form --- */
    /* A page from firmware without phrases sends none of the fields: that is
     * not "delete them all", and the caller keeps what is stored. */
    CHECK_EQ_INT(parse("ssid=x&pass=y&sendkey=0"), PHRASES_ABSENT);
    CHECK_EQ_INT(ph.count, 0);

    /* Every field present and empty (a page with nothing written) is a list
     * of none, which is a real answer. */
    CHECK_EQ_INT(parse("ph0=&ph1=&ph2=&ph3=&ph4=&ph5=&ph6=&ph7=&ph8=&ph9="), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 0);

    /* In their order, decoded, with the gaps closed. */
    CHECK_EQ_INT(parse("ssid=x&ph0=On+my+way%21&ph1=&ph2=Thanks&ph3=+++&ph4=Caf%C3%A9"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 3);
    CHECK_EQ_STR(ph.text[0], "On my way!");
    CHECK_EQ_STR(ph.text[1], "Thanks");
    CHECK_EQ_STR(ph.text[2], "Caf\xc3\xa9");

    /* Tidied as a transcript is: a newline or a tab would press a key of its
     * own (Enter, Tab) in the middle of the phrase, so they are spaces; runs
     * of whitespace are one; the ends are trimmed; control characters and
     * broken UTF-8 go. */
    CHECK_EQ_INT(parse("ph0=%0D%0Aline+one%0A%0Aline%09two++%0A"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 1);
    CHECK_EQ_STR(ph.text[0], "line one line two");
    CHECK_EQ_INT(parse("ph0=a%07b%1Bc&ph1=%FF%FE&ph2=d%C3"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 2); /* ph1 was nothing but broken bytes */
    CHECK_EQ_STR(ph.text[0], "abc");
    CHECK_EQ_STR(ph.text[1], "d");
    /* A NUL ends the phrase rather than hiding the rest of it from a check. */
    CHECK_EQ_INT(parse("ph0=ab%00cd"), PHRASES_OK);
    CHECK_EQ_STR(ph.text[0], "ab");

    /* Only ph0..ph9; a field that merely starts with a phrase's name is not
     * one, and neither is an eleventh. */
    CHECK_EQ_INT(parse("ph10=x&ph=y&ph0x=z&phrase=w"), PHRASES_ABSENT);
    CHECK_EQ_INT(parse("ph9=last&ph10=over"), PHRASES_OK);
    CHECK_EQ_INT(ph.count, 1);
    CHECK_EQ_STR(ph.text[0], "last");

    /* All ten, each as long as a phrase may be. */
    {
        size_t w = 0;
        for (int i = 0; i < PHRASES_MAX; i++) {
            w += (size_t)snprintf(big + w, sizeof(big) - w, "%sph%d=", i ? "&" : "", i);
            for (int k = 0; k < PHRASE_CAP - 1; k++) big[w++] = (char)('a' + (i + k) % 26);
        }
        big[w] = '\0';
        CHECK_EQ_INT(phrases_from_form(big, w, &ph), PHRASES_OK);
        CHECK_EQ_INT(ph.count, PHRASES_MAX);
        CHECK_EQ_INT((long long)strlen(ph.text[9]), PHRASE_CAP - 1);
        CHECK(ph.text[9][0] == 'j');
    }

    /* One byte over is refused, never cut: the number is the field's, 1-based,
     * for the page to say which. Percent escapes count as the byte they
     * stand for. */
    {
        size_t w = (size_t)snprintf(big, sizeof(big), "ph0=ok&ph1=");
        for (int k = 0; k < PHRASE_CAP; k++) big[w++] = 'x';
        big[w] = '\0';
        CHECK_EQ_INT(phrases_from_form(big, w, &ph), 2);
        CHECK_EQ_INT(ph.count, 0);
        w = (size_t)snprintf(big, sizeof(big), "ph4=");
        for (int k = 0; k < (PHRASE_CAP - 1) / 2; k++) w += (size_t)snprintf(big + w, sizeof(big) - w, "%%C3%%A9");
        big[w] = '\0';
        CHECK_EQ_INT(phrases_from_form(big, w, &ph), PHRASES_OK); /* 200 two-byte letters fit */
        CHECK_EQ_INT(ph.count, 1);
        w += (size_t)snprintf(big + w, sizeof(big) - w, "%%C3%%A9");
        CHECK_EQ_INT(phrases_from_form(big, w, &ph), 5); /* 201 do not */
    }
    /* A malformed escape is refused the same way. */
    CHECK_EQ_INT(parse("ph0=fine&ph3=bad%zz"), 4);
    CHECK_EQ_INT(ph.count, 0);
    CHECK_EQ_INT(parse("ph0=trunc%4"), 1);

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
        char longp[PHRASE_CAP];
        memset(longp, 'w', sizeof(longp) - 1);
        longp[sizeof(longp) - 1] = '\0';
        CHECK_EQ_INT(phrase_preview(longp, buf, 48), 47);
        CHECK(memcmp(buf + 44, "\xe2\x80\xa6", 4) == 0);
    }
})
