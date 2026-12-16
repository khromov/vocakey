#include <string.h>

#include "core/vkserver.h"
#include "test_util.h"

TEST_MAIN("vkserver", {
    /* --- which endpoint is the VocaKey server's: its URL, to the letter --- */
    CHECK_EQ_STR(VKSERVER_URL, "https://vocakey.dev/v1/audio/transcriptions");
    CHECK(vkserver_is("https://vocakey.dev/v1/audio/transcriptions"));
    CHECK(!vkserver_is("https://vocakey.dev/v1/audio/transcriptions/"));
    CHECK(!vkserver_is("http://vocakey.dev/v1/audio/transcriptions"));
    CHECK(!vkserver_is("https://VOCAKEY.dev/v1/audio/transcriptions"));
    CHECK(!vkserver_is("https://vocakey.dev"));
    CHECK(!vkserver_is("https://api.openai.com/v1/audio/transcriptions"));
    CHECK(!vkserver_is(""));

    /* --- what is at its host gets the built-in key, never a profile's own: the URL itself, and anything else
     * there --- */
    CHECK(vkserver_host(VKSERVER_URL));
    CHECK(vkserver_host("https://vocakey.dev/v1/audio/transcriptions/"));
    CHECK(vkserver_host("https://vocakey.dev/v2/anything?model=x"));
    CHECK(vkserver_host("https://vocakey.dev"));
    CHECK(vkserver_host("https://vocakey.dev/"));
    CHECK(vkserver_host("https://vocakey.dev?x=1"));
    CHECK(vkserver_host("https://vocakey.dev#top"));
    CHECK(vkserver_host("http://vocakey.dev/v1/audio/transcriptions"));   /* plain http: the same host */
    CHECK(vkserver_host("https://vocakey.dev:443/v1/audio/transcriptions"));
    CHECK(vkserver_host("https://vocakey.dev:8443/"));
    CHECK(vkserver_host("https://VocaKey.DEV/v1/audio/transcriptions")); /* a host name has no case */
    CHECK(vkserver_host("HTTPS://VOCAKEY.DEV/V1"));
    CHECK(vkserver_host("https://vocakey.dev./v1/audio/transcriptions")); /* the same host, spelled in full */
    CHECK(vkserver_host("https://vocakey.dev.:443/"));
    /* The device refuses an '@' in an endpoint, but one stored by other means still names this host */
    CHECK(vkserver_host("https://user@vocakey.dev/v1/audio/transcriptions"));
    CHECK(vkserver_host("https://user:pw@vocakey.dev:443/"));
    CHECK(vkserver_host("https://a@b@vocakey.dev/"));
    CHECK(vkserver_host("vocakey.dev/v1/audio/transcriptions"));          /* no scheme */
    CHECK(vkserver_host("vocakey.dev/v1?next=https://example.com/"));     /* a "://" in the query is no scheme */

    /* --- and every other host gets the profile's key --- */
    CHECK(!vkserver_host("https://api.openai.com/v1/audio/transcriptions"));
    CHECK(!vkserver_host("http://192.168.1.50:8000/v1/audio/transcriptions"));
    CHECK(!vkserver_host("https://vocakey.dev.example.com/v1/audio/transcriptions"));
    CHECK(!vkserver_host("https://example.com/vocakey.dev/v1/audio/transcriptions"));
    CHECK(!vkserver_host("https://example.com/?to=https://vocakey.dev/"));
    CHECK(!vkserver_host("https://example.com#vocakey.dev"));
    CHECK(!vkserver_host("https://vocakey.dev@example.com/"));            /* a user name, not the host */
    CHECK(!vkserver_host("https://notvocakey.dev/"));
    CHECK(!vkserver_host("https://api.vocakey.dev/"));                    /* another host */
    CHECK(!vkserver_host("https://vocakey.de/"));
    CHECK(!vkserver_host("https://vocakey.devs/"));
    CHECK(!vkserver_host("https://vocakey.dev../"));
    CHECK(!vkserver_host("https://vocakey-dev/"));
    CHECK(!vkserver_host("https://"));
    CHECK(!vkserver_host("https://:443/"));
    CHECK(!vkserver_host("https://./"));
    CHECK(!vkserver_host(""));

    /* --- another service by its host, as the same test tells it (core/sttfmt.h) --- */
    CHECK(vkserver_host_is("https://api.openai.com/v1/audio/transcriptions", "api.openai.com"));
    CHECK(vkserver_host_is("HTTPS://API.OPENAI.COM.:443/x", "api.openai.com"));
    CHECK(!vkserver_host_is("https://api.openai.com.example.com/", "api.openai.com"));
    CHECK(!vkserver_host_is(VKSERVER_URL, "api.openai.com"));
    CHECK(vkserver_host_is(VKSERVER_URL, VKSERVER_HOST));

    /* --- its certificate is always checked: "Accept any certificate", stored on beside an endpoint at its host,
     * is off, however that endpoint is spelled; anywhere else it is what the profile has --- */
    CHECK(!vkserver_any_cert(VKSERVER_URL, true));
    CHECK(!vkserver_any_cert("https://VOCAKEY.DEV/v1/audio/transcriptions", true));
    CHECK(!vkserver_any_cert("https://vocakey.dev:443/v1/audio/transcriptions", true));
    CHECK(!vkserver_any_cert("https://vocakey.dev./v1/audio/transcriptions", true));
    CHECK(!vkserver_any_cert("https://vocakey.dev/v2/anything", true));
    CHECK(!vkserver_any_cert("https://user@vocakey.dev/", true));
    CHECK(!vkserver_any_cert(VKSERVER_URL, false));
    CHECK(vkserver_any_cert("https://10.0.0.2:8443/v1/audio/transcriptions", true));
    CHECK(vkserver_any_cert("https://whisper.lan/v1/audio/transcriptions", true));
    CHECK(vkserver_any_cert("https://vocakey.dev.example.com/v1/audio/transcriptions", true)); /* another host */
    CHECK(!vkserver_any_cert("https://10.0.0.2:8443/v1/audio/transcriptions", false));
    CHECK(!vkserver_any_cert("https://api.openai.com/v1/audio/transcriptions", false));

    /* --- base64, as the built-in key is kept: RFC 4648's own examples --- */
    char out[32];
    static const struct {
        const char *b64, *text;
    } RFC[] = {
        {"", ""},             {"Zg==", "f"},         {"Zm8=", "fo"},         {"Zm9v", "foo"},
        {"Zm9vYg==", "foob"}, {"Zm9vYmE=", "fooba"}, {"Zm9vYmFy", "foobar"},
    };
    for (size_t i = 0; i < sizeof(RFC) / sizeof(RFC[0]); i++) {
        memset(out, 'x', sizeof(out));
        CHECK_EQ_INT(vkserver_b64_decode(RFC[i].b64, out, sizeof(out)), (int)strlen(RFC[i].text));
        CHECK_EQ_STR(out, RFC[i].text);
    }
    /* Every character of the alphabet, and bytes that are no text */
    static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char all[49];
    CHECK_EQ_INT(vkserver_b64_decode(ALPHABET, all, sizeof(all)), 48);
    CHECK(memcmp(all,
                 "\x00\x10\x83\x10\x51\x87\x20\x92\x8b\x30\xd3\x8f\x41\x14\x93\x51\x55\x97\x61\x96\x9b\x71\xd7\x9f"
                 "\x82\x18\xa3\x92\x59\xa7\xa2\x9a\xab\xb2\xdb\xaf\xc3\x1c\xb3\xd3\x5d\xb7\xe3\x9e\xbb\xf3\xdf\xbf",
                 48) == 0);
    CHECK_EQ_INT(vkserver_b64_decode("AAEC/w==", out, sizeof(out)), 4);
    CHECK(memcmp(out, "\x00\x01\x02\xff", 5) == 0); /* and the terminator after them */
    /* What is not base64 as an encoder writes it: refused whole, with nothing of it left in the buffer */
    static const char *const BAD[] = {
        "Zg",       /* not a multiple of four: padding is not optional */
        "Zg=",      "Zm9vY",
        "Zm9v\n",   /* no line breaks */
        "Zm 9",     "Zm-_",     /* the URL alphabet is another one */
        "Zm9*",     "=m9v",     "Z=9v",     "Zm=v",     /* padding only at the end */
        "Zg==Zm9v", "Zm8=Zm9v", "====",     "Z===",
        "Zh==",     "Zm9=",     /* bits left over: no encoder writes these */
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        memset(out, 'x', sizeof(out));
        CHECK_EQ_INT(vkserver_b64_decode(BAD[i], out, sizeof(out)), -1);
        CHECK_EQ_STR(out, "");
    }
    memset(out, 'x', sizeof(out));
    CHECK_EQ_INT(vkserver_b64_decode("Zm9vYmFy****", out, sizeof(out)), -1);
    CHECK(memcmp(out, "\0\0\0\0\0\0", 6) == 0); /* the six bytes decoded before the bad group are wiped */
    /* It fits with its terminator, or nothing is written past the buffer */
    char six[7] = "xxxxxx", guard[8] = "xxxxxxx";
    CHECK_EQ_INT(vkserver_b64_decode("Zm9vYmFy", six, sizeof(six)), 6);
    CHECK_EQ_STR(six, "foobar");
    CHECK_EQ_INT(vkserver_b64_decode("Zm9vYmFy", guard, 6), -1);
    CHECK_EQ_STR(guard, "");
    CHECK_EQ_STR(guard + 6, "x"); /* past the six it was given: untouched */
    CHECK_EQ_INT(vkserver_b64_decode("Zg==", guard, 1), -1);
    CHECK_EQ_INT(vkserver_b64_decode("", guard, 1), 0);
    CHECK_EQ_INT(vkserver_b64_decode("Zg==", guard, 0), -1);

    /* --- the built-in key: what the constant decodes to, never spelled out here (core/vkserver.h says why). A text
     * of its length, with nothing in it that a header could not carry: no space, no control character --- */
    char key[VKSERVER_KEY_CAP];
    memset(key, 'x', sizeof(key));
    const size_t n = vkserver_key(key, sizeof(key));
    CHECK_EQ_INT(n, 18);
    CHECK_EQ_INT(VKSERVER_KEY_CAP, 19);
    CHECK_EQ_INT(strlen(key), n);
    int printable = 0;
    for (size_t i = 0; i < n; i++) {
        printable += key[i] > 0x20 && key[i] < 0x7f;
    }
    CHECK_EQ_INT(printable, 18);
    /* The same every time, and not the base64 itself */
    char again[VKSERVER_KEY_CAP];
    CHECK_EQ_INT(vkserver_key(again, sizeof(again)), n);
    CHECK(memcmp(key, again, sizeof(key)) == 0);
    CHECK(strcmp(key, VKSERVER_KEY_B64) != 0);
    /* A buffer too small for it gets none of it */
    char small[VKSERVER_KEY_CAP - 1];
    memset(small, 'x', sizeof(small));
    CHECK_EQ_INT(vkserver_key(small, sizeof(small)), 0);
    int left = 0;
    for (size_t i = 0; i < sizeof(small); i++) {
        left += small[i] != 0 && small[i] != 'x'; /* wiped where it had been written, untouched past that */
    }
    CHECK_EQ_INT(small[0], 0);
    CHECK_EQ_INT(left, 0);
    memset(key, 0, sizeof(key));
    memset(again, 0, sizeof(again));
})
