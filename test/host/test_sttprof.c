#include <string.h>

#include "core/sttprof.h"
#include "test_util.h"

TEST_MAIN("sttprof", {
    /* --- where each is stored --- */
    /* Profile 0 is the single service of firmware before profiles, under its keys: an update reads it as it was */
    const sttprof_keys_t *k0 = sttprof_keys(0);
    CHECK_EQ_STR(k0->url, "stt_url");
    CHECK_EQ_STR(k0->model, "stt_model");
    CHECK_EQ_STR(k0->lang, "stt_lang");
    CHECK_EQ_STR(k0->key, "apikey");
    CHECK_EQ_STR(k0->cert, "stt_anycert");
    /* Out of range is profile 0's, never past the table */
    CHECK(sttprof_keys(-1) == k0);
    CHECK(sttprof_keys(STTPROF_COUNT) == k0);
    /* Every key fits NVS (15 characters) and none is another's, nor the index of the one in use, nor the other
     * settings' keys that share the namespace (main/config_store.c) */
    static const char *const OTHERS[] = {"ssid",  "pass",     "sendkey",   "orient",    "kbd_layout",
                                         "upd_unasked", "lan_pin", "ui_bright", "ui_aon", "ui_dim_s",
                                         "ui_bt", "ui_beep_vol", "phrases", STTPROF_KEY_IN_USE};
    const char *all[STTPROF_COUNT * 6];
    int n = 0;
    for (int k = 0; k < STTPROF_COUNT; k++) {
        const sttprof_keys_t *s = sttprof_keys(k);
        const char *f[6] = {s->name, s->url, s->model, s->lang, s->key, s->cert};
        for (int i = 0; i < 6; i++) all[n++] = f[i];
    }
    CHECK(strlen(STTPROF_KEY_IN_USE) <= 15);
    for (int i = 0; i < n; i++) {
        CHECK(strlen(all[i]) > 0 && strlen(all[i]) <= 15);
        for (int j = i + 1; j < n; j++) CHECK(strcmp(all[i], all[j]) != 0);
        for (size_t o = 0; o < sizeof(OTHERS) / sizeof(OTHERS[0]); o++) CHECK(strcmp(all[i], OTHERS[o]) != 0);
    }

    /* --- which exist --- */
    CHECK(sttprof_used(0, "", false));  /* always: an empty endpoint is the default one */
    CHECK(!sttprof_used(1, "", false)); /* a free slot */
    CHECK(sttprof_used(1, "https://api.groq.com/openai/v1/audio/transcriptions", false));
    CHECK(sttprof_used(3, "", true));   /* too long for this firmware is still a profile */

    /* --- which is in use --- */
    CHECK_EQ_INT(sttprof_in_use(0, 0x1), 0);
    CHECK_EQ_INT(sttprof_in_use(2, 0x5), 2);
    CHECK_EQ_INT(sttprof_in_use(2, 0x3), 0); /* removed: back to the first */
    CHECK_EQ_INT(sttprof_in_use(-1, 0xf), 0);
    CHECK_EQ_INT(sttprof_in_use(STTPROF_COUNT, 0xff), 0);
    CHECK_EQ_INT(sttprof_in_use(255, 0xf), 0); /* whatever a corrupt store holds */

    /* --- what the screens call them --- */
    char s[25];
    sttprof_host("https://api.openai.com/v1/audio/transcriptions", s, sizeof(s));
    CHECK_EQ_STR(s, "api.openai.com");
    sttprof_host("http://10.0.0.2:8000/v1/audio/transcriptions", s, sizeof(s));
    CHECK_EQ_STR(s, "10.0.0.2:8000");
    sttprof_host("http://whisper.lan", s, sizeof(s));
    CHECK_EQ_STR(s, "whisper.lan");
    sttprof_host("", s, sizeof(s));
    CHECK_EQ_STR(s, "");
    sttprof_host("https://a-very-long-host-name.example.com/v1", s, 8);
    CHECK_EQ_STR(s, "a-very-");

    sttprof_title(1, "Groq", "https://api.groq.com/openai/v1/audio/transcriptions", s, sizeof(s));
    CHECK_EQ_STR(s, "Groq");
    sttprof_title(1, "", "https://api.groq.com/openai/v1/audio/transcriptions", s, sizeof(s));
    CHECK_EQ_STR(s, "api.groq.com");
    sttprof_title(2, "", "", s, sizeof(s));
    CHECK_EQ_STR(s, "Profile 3");
    sttprof_title(1, "   ", "https://api.groq.com/openai/v1/audio/transcriptions", s, sizeof(s));
    CHECK_EQ_STR(s, "api.groq.com"); /* spaces are no name, as the page has it */
    /* A name at its limit (24 bytes of UTF-8) fits the name's own buffer whole */
    sttprof_title(0, "Sjuksköterska på jobb", "", s, sizeof(s));
    CHECK_EQ_STR(s, "Sjuksköterska på jobb");

    CHECK(sttprof_name_ok(""));
    CHECK(sttprof_name_ok("Home server"));
    CHECK(sttprof_name_ok("Café ☕"));
    CHECK(!sttprof_name_ok("two\nlines"));
    CHECK(!sttprof_name_ok("tab\there"));
    CHECK(!sttprof_name_ok("del\x7f"));
})
