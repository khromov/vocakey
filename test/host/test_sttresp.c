#include <string.h>

#include "core/sttresp.h"
#include "test_util.h"

static char out[256];

static int text(const char *body) { return sttresp_text(body, strlen(body), out, sizeof(out)); }

TEST_MAIN("sttresp", {
    /* --- what OpenAI sends for response_format=json --- */
    CHECK_EQ_INT(text("{\"text\":\"Hello world.\"}"), 12);
    CHECK_EQ_STR(out, "Hello world.");
    CHECK_EQ_INT(text("{\"text\": \"Hi\", \"usage\": {\"type\": \"tokens\", \"input_tokens\": 14, "
                      "\"output_tokens\": 2, \"total_tokens\": 16}}"),
                 2);
    CHECK_EQ_STR(out, "Hi");
    /* Any member order, any whitespace. */
    CHECK(text(" \n{\r\n  \"usage\" : {\"seconds\": 3.5e0, \"ok\": true, \"none\": null},\n  \"text\" : \"Later\"\n}\n") == 5);
    CHECK_EQ_STR(out, "Later");

    /* --- a "text" inside a nested value is not the transcript --- */
    CHECK(text("{\"segments\":[{\"id\":0,\"text\":\"inner\"},[1,[2,{\"a\":\"}]\"}]]],\"text\":\"outer\"}") == 5);
    CHECK_EQ_STR(out, "outer");

    /* --- escapes --- */
    CHECK(text("{\"text\":\"Line\\nTwo \\\"quoted\\\" back\\\\slash \\/ tab\\t.\"}") > 0);
    CHECK_EQ_STR(out, "Line\nTwo \"quoted\" back\\slash / tab\t.");
    CHECK(text("{\"text\":\"caf\\u00e9 \\u20AC \\ud83d\\ude00\"}") > 0);
    CHECK_EQ_STR(out, "caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80");
    CHECK(text("{\"text\":\"lone \\ud83d half, \\ude00 other\"}") > 0); /* each becomes U+FFFD */
    CHECK_EQ_STR(out, "lone \xef\xbf\xbd half, \xef\xbf\xbd other");
    /* Raw UTF-8 passes through. */
    CHECK(text("{\"text\":\"\xc3\xbcn\xc3\xaf" "code \xe2\x9c\x93\"}") > 0);
    CHECK_EQ_STR(out, "\xc3\xbcn\xc3\xaf" "code \xe2\x9c\x93");
    CHECK_EQ_INT(text("{\"text\":\"\"}"), 0);
    CHECK_EQ_STR(out, "");

    /* --- a server that ignores the format answers plain text: taken as is --- */
    CHECK_EQ_INT(text("Hello there.\n"), 13);
    CHECK_EQ_STR(out, "Hello there.\n");
    CHECK_EQ_INT(text(""), 0);

    /* --- no transcript, or broken JSON: -1 and an empty string --- */
    CHECK_EQ_INT(text("{}"), -1);
    CHECK_EQ_STR(out, "");
    CHECK_EQ_INT(text("{\"error\":{\"message\":\"nope\"}}"), -1);
    CHECK_EQ_INT(text("{\"text\":null}"), -1);
    CHECK_EQ_INT(text("{\"textual\":\"x\"}"), -1);
    CHECK_EQ_INT(text("{\"text\":\"unterminated"), -1);
    CHECK_EQ_INT(text("{\"text\":\"bad \\q escape\"}"), -1);
    CHECK_EQ_INT(text("{\"text\":\"raw\nnewline\"}"), -1);
    CHECK_EQ_INT(text("{\"text\" \"missing colon\"}"), -1);
    /* Well-formed, but nested deeper than the parser will follow: refused for the depth. */
    char deep[200] = "{\"a\":";
    for (int i = 0; i < 40; i++) strcat(deep, "[");
    for (int i = 0; i < 40; i++) strcat(deep, "]");
    strcat(deep, ",\"text\":\"x\"}");
    CHECK_EQ_INT(text(deep), -1);
    /* Twenty deep is fine. */
    char ok[200] = "{\"a\":";
    for (int i = 0; i < 20; i++) strcat(ok, "[");
    for (int i = 0; i < 20; i++) strcat(ok, "]");
    strcat(ok, ",\"text\":\"x\"}");
    CHECK_EQ_INT(text(ok), 1);

    /* A key that only starts with "text" is not "text", even when it does not fit the key buffer. */
    CHECK_EQ_INT(text("{\"text\xf0\x9f\x98\x80\":\"WRONG\",\"text\":\"right\"}"), 5);
    CHECK_EQ_STR(out, "right");
    CHECK_EQ_INT(text("{\"text\\ud83d\\ude00\":\"WRONG\",\"text\":\"right\"}"), 5);
    CHECK_EQ_STR(out, "right");

    /* A broken UTF-8 sequence cannot swallow the closing quote: a 3-byte lead with no continuation. */
    CHECK_EQ_INT(text("{\"text\":\"ab\xe2\"}"), 3);

    /* --- cut short at a character boundary --- */
    char small[4];
    const char *three = "{\"text\":\"\xc3\xa9\xc3\xa9\xc3\xa9\"}";
    CHECK_EQ_INT(sttresp_text(three, strlen(three), small, sizeof(small)), 2);
    CHECK_EQ_STR(small, "\xc3\xa9");
    CHECK_EQ_INT(sttresp_text("\xc3\xa9\xc3\xa9\xc3\xa9", 6, small, sizeof(small)), 2); /* plain text too */
    CHECK_EQ_STR(small, "\xc3\xa9");

    /* --- \u0000 is dropped: it would end the transcript for textnorm and the keyboard --- */
    CHECK_EQ_INT(text("{\"text\":\"hello\\u0000 world\"}"), 11);
    CHECK_EQ_STR(out, "hello world");

    /* --- an empty answer, even with no body at all --- */
    CHECK_EQ_INT(sttresp_text(NULL, 0, out, sizeof(out)), 0);
    CHECK_EQ_STR(out, "");

    /* --- in place, as stt_client.c does it --- */
    char body[] = "{\"usage\":{\"n\":1},\"text\":\"In place \\u00e9 \\ud83d\\ude00.\"}";
    CHECK(sttresp_text(body, strlen(body), body, sizeof(body)) > 0);
    CHECK_EQ_STR(body, "In place \xc3\xa9 \xf0\x9f\x98\x80.");
    char plain[] = "  plain in place";
    CHECK_EQ_INT(sttresp_text(plain, strlen(plain), plain, sizeof(plain)), (int)strlen("  plain in place"));
    CHECK_EQ_STR(plain, "  plain in place");
})
