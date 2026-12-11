#include "core/formdec.h"
#include "test_util.h"

static int get(const char *body, const char *name, char *out, size_t cap)
{
    return form_get(body, strlen(body), name, out, cap);
}

static int num(const char *body, const char *name, unsigned max, unsigned *out)
{
    return form_get_uint(body, strlen(body), name, max, out);
}

TEST_MAIN("formdec", {
    char v[64];

    /* --- the happy path --- */
    CHECK_EQ_INT(get("ssid=home&pass=secret", "ssid", v, sizeof(v)), 4);
    CHECK_EQ_STR(v, "home");
    CHECK_EQ_INT(get("ssid=home&pass=secret", "pass", v, sizeof(v)), 6);
    CHECK_EQ_STR(v, "secret");

    /* First and last field, and a single-field body. */
    CHECK(get("a=1&b=2&c=3", "a", v, sizeof(v)) == 1); CHECK_EQ_STR(v, "1");
    CHECK(get("a=1&b=2&c=3", "c", v, sizeof(v)) == 1); CHECK_EQ_STR(v, "3");
    CHECK(get("only=x", "only", v, sizeof(v)) == 1);   CHECK_EQ_STR(v, "x");

    /* --- whole-key matching ---
     * "pass" must not match "password". Getting this wrong hands the Wi-Fi
     * password field whatever the API-key field contained, or vice versa. */
    CHECK_EQ_INT(get("password=wrong&pass=right", "pass", v, sizeof(v)), 5);
    CHECK_EQ_STR(v, "right");
    CHECK_EQ_INT(get("pass=right&password=wrong", "password", v, sizeof(v)), 5);
    CHECK_EQ_STR(v, "wrong");
    /* A key that is a suffix of another must not match either. */
    CHECK_EQ_INT(get("mypass=x", "pass", v, sizeof(v)), FORMDEC_NOT_FOUND);

    /* --- percent and plus decoding --- */
    CHECK_EQ_INT(get("k=%41%42", "k", v, sizeof(v)), 2); CHECK_EQ_STR(v, "AB");
    CHECK_EQ_INT(get("k=a+b", "k", v, sizeof(v)), 3);    CHECK_EQ_STR(v, "a b");
    CHECK_EQ_INT(get("k=%2b", "k", v, sizeof(v)), 1);    CHECK_EQ_STR(v, "+");
    CHECK_EQ_INT(get("k=%2F", "k", v, sizeof(v)), 1);    CHECK_EQ_STR(v, "/");
    /* Lower and upper hex both decode. */
    CHECK_EQ_INT(get("k=%7e", "k", v, sizeof(v)), 1);    CHECK_EQ_STR(v, "~");
    CHECK_EQ_INT(get("k=%7E", "k", v, sizeof(v)), 1);    CHECK_EQ_STR(v, "~");

    /* A Wi-Fi password with the characters that actually break naive parsers. */
    CHECK_EQ_INT(get("pass=p%26w%3Dd%2Bx", "pass", v, sizeof(v)), 7);
    CHECK_EQ_STR(v, "p&w=d+x");

    /* A realistic OpenAI key survives intact. */
    CHECK_EQ_INT(get("key=sk-proj-AbC_123-xyz", "key", v, sizeof(v)), 19);
    CHECK_EQ_STR(v, "sk-proj-AbC_123-xyz");

    /* --- malformed escapes must be rejected, not read past the end --- */
    CHECK_EQ_INT(get("k=%zz", "k", v, sizeof(v)), FORMDEC_BAD);
    CHECK_EQ_INT(get("k=%4", "k", v, sizeof(v)), FORMDEC_BAD);   /* truncated */
    CHECK_EQ_INT(get("k=%", "k", v, sizeof(v)), FORMDEC_BAD);
    CHECK_EQ_INT(get("k=%4g", "k", v, sizeof(v)), FORMDEC_BAD);
    /* Truncated escape immediately before the next field: must not consume '&'. */
    CHECK_EQ_INT(get("k=%&j=1", "k", v, sizeof(v)), FORMDEC_BAD);
    CHECK_EQ_INT(get("k=ab%", "k", v, sizeof(v)), FORMDEC_BAD);
    /* On a bad value, out is cleared rather than left half-decoded. */
    CHECK_EQ_STR(v, "");

    /* --- missing, empty, degenerate --- */
    CHECK_EQ_INT(get("a=1", "b", v, sizeof(v)), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(get("", "a", v, sizeof(v)), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(get("a=", "a", v, sizeof(v)), 0);  CHECK_EQ_STR(v, "");
    CHECK_EQ_INT(get("a=&b=2", "a", v, sizeof(v)), 0); CHECK_EQ_STR(v, "");
    CHECK_EQ_INT(get("a=&b=2", "b", v, sizeof(v)), 1); CHECK_EQ_STR(v, "2");
    /* A pair with no '=' is skipped, not matched. */
    CHECK_EQ_INT(get("novalue&a=1", "novalue", v, sizeof(v)), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(get("novalue&a=1", "a", v, sizeof(v)), 1);
    /* Stray separators. */
    CHECK_EQ_INT(get("&&a=1&&", "a", v, sizeof(v)), 1); CHECK_EQ_STR(v, "1");
    CHECK_EQ_INT(get("=orphan&a=1", "a", v, sizeof(v)), 1);

    /* An '=' inside the value belongs to the value. */
    CHECK_EQ_INT(get("a=x=y", "a", v, sizeof(v)), 3); CHECK_EQ_STR(v, "x=y");

    /* --- overflow refuses rather than truncating a credential --- */
    char small[4];
    CHECK_EQ_INT(get("a=abc", "a", small, sizeof(small)), 3); /* exactly fits with NUL */
    CHECK_EQ_STR(small, "abc");
    CHECK_EQ_INT(get("a=abcd", "a", small, sizeof(small)), FORMDEC_BAD);
    CHECK_EQ_STR(small, "");
    /* Overflow detected mid-escape, too. */
    CHECK_EQ_INT(get("a=abc%41", "a", small, sizeof(small)), FORMDEC_BAD);

    /* NUL bytes cannot be smuggled in to truncate a stored credential: the
     * values are kept as C strings, so one with a NUL in it is refused, escaped
     * or raw. */
    CHECK_EQ_INT(get("a=x%00y", "a", v, sizeof(v)), FORMDEC_BAD);
    CHECK_EQ_STR(v, "");
    CHECK_EQ_INT(get("a=%00", "a", v, sizeof(v)), FORMDEC_BAD);
    CHECK_EQ_INT(form_get("a=x\0y", 5, "a", v, sizeof(v)), FORMDEC_BAD);
    CHECK_EQ_INT(get("b=%00&a=1", "a", v, sizeof(v)), 1); /* another field's is not this one's */

    /* Defensive arguments. */
    CHECK_EQ_INT(form_get(NULL, 0, "a", v, sizeof(v)), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(form_get("a=1", 3, NULL, v, sizeof(v)), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(form_get("a=1", 3, "a", NULL, 10), FORMDEC_BAD);
    CHECK_EQ_INT(form_get("a=1", 3, "a", v, 0), FORMDEC_BAD);

    /* body_len is honoured over any NUL: a short length must not read on. */
    CHECK_EQ_INT(form_get("a=1&b=2", 3, "b", v, sizeof(v)), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(form_get("a=1&b=2", 3, "a", v, sizeof(v)), 1);

    /* --- whole numbers (the device's own preferences, from a settings file) --- */
    unsigned u = 77;
    CHECK_EQ_INT(num("dim=30&beep=65", "dim", 300, &u), 0);
    CHECK_EQ_INT(u, 30);
    CHECK_EQ_INT(num("dim=30&beep=65", "beep", 100, &u), 0);
    CHECK_EQ_INT(u, 65);
    CHECK_EQ_INT(num("a=0", "a", 0, &u), 0);
    CHECK_EQ_INT(u, 0);
    CHECK_EQ_INT(num("a=007", "a", 8, &u), 0); /* leading zeros are digits too */
    CHECK_EQ_INT(u, 7);
    CHECK_EQ_INT(num("a=300", "a", 300, &u), 0);
    CHECK_EQ_INT(u, 300);
    CHECK_EQ_INT(num("a=%31", "a", 9, &u), 0); /* an escaped digit is a digit */
    CHECK_EQ_INT(u, 1);
    u = 77;
    CHECK_EQ_INT(num("a=301", "a", 300, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("b=1", "a", 9, &u), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(num("a=", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=-1", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=%2B1", "a", 9, &u), FORMDEC_BAD); /* "+1" */
    CHECK_EQ_INT(num("a=+1", "a", 9, &u), FORMDEC_BAD);   /* " 1" */
    CHECK_EQ_INT(num("a=1%20", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=1x", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=1.0", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=0x1", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=1%00", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=%zz", "a", 9, &u), FORMDEC_BAD);
    /* Six digits are refused before they are added up, and a number too long
     * for the field's buffer too: nothing wraps round into range. */
    CHECK_EQ_INT(num("a=000001", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=4294967297", "a", 9, &u), FORMDEC_BAD);
    CHECK_EQ_INT(num("a=99999", "a", 65535, &u), FORMDEC_BAD);
    CHECK_EQ_INT(u, 77); /* untouched by every refusal */

    /* --- a switch the page sends only when it was changed there: "saver"
     * (Battery saver), as post_save reads it: form_get_uint with max 1. "1"
     * or "0"; absent keeps what is stored; anything else is a malformed
     * form, never a guess at on or off. --- */
    unsigned sv = 7;
    CHECK_EQ_INT(num("ssid=Home&orient=0&saver=1&pin=123456", "saver", 1, &sv), 0);
    CHECK_EQ_INT(sv, 1);
    CHECK_EQ_INT(num("saver=0", "saver", 1, &sv), 0);
    CHECK_EQ_INT(sv, 0);
    sv = 7;
    CHECK_EQ_INT(num("ssid=Home&orient=0&unasked=1", "saver", 1, &sv), FORMDEC_NOT_FOUND);
    CHECK_EQ_INT(num("xsaver=1&savers=1&save=1", "saver", 1, &sv), FORMDEC_NOT_FOUND); /* a whole key only */
    CHECK_EQ_INT(num("saver=2", "saver", 1, &sv), FORMDEC_BAD);
    CHECK_EQ_INT(num("saver=", "saver", 1, &sv), FORMDEC_BAD);
    CHECK_EQ_INT(num("saver", "saver", 1, &sv), FORMDEC_NOT_FOUND); /* no '=': not a field */
    CHECK_EQ_INT(num("saver=on", "saver", 1, &sv), FORMDEC_BAD); /* a checkbox's own word for it */
    CHECK_EQ_INT(num("saver=true", "saver", 1, &sv), FORMDEC_BAD);
    CHECK_EQ_INT(num("saver=-1", "saver", 1, &sv), FORMDEC_BAD);
    CHECK_EQ_INT(sv, 7);
    /* Sent twice, the first counts (as for every field) */
    CHECK_EQ_INT(num("saver=1&saver=0", "saver", 1, &sv), 0);
    CHECK_EQ_INT(sv, 1);
})
