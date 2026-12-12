#include "core/cfgread.h"
#include "test_util.h"

#define ALL (CFGREAD_SSID | CFGREAD_PASS | CFGREAD_KEY | CFGREAD_URL | CFGREAD_MODEL | CFGREAD_LANG | CFGREAD_LAYOUT | CFGREAD_NAME)

TEST_MAIN("cfgread", {
    /* --- a load: the key goes with an unreadable endpoint, and only then --- */
    CHECK_EQ_INT(cfgread_withhold(0), 0);
    CHECK_EQ_INT(cfgread_withhold(CFGREAD_URL), CFGREAD_URL | CFGREAD_KEY);
    CHECK_EQ_INT(cfgread_withhold(CFGREAD_KEY), CFGREAD_KEY);
    CHECK_EQ_INT(cfgread_withhold(CFGREAD_URL | CFGREAD_MODEL), CFGREAD_URL | CFGREAD_KEY | CFGREAD_MODEL);
    for (unsigned m = 0; m <= ALL; m++) {
        /* Never takes a mark away; adds none but the key */
        CHECK_EQ_INT(cfgread_withhold(m) & m, m);
        CHECK_EQ_INT(cfgread_withhold(m) & ~(m | CFGREAD_KEY), 0);
    }

    /* --- an upload: refused while the endpoint or the key is unknown, and only then --- */
    CHECK(cfgread_upload_refusal(0) == NULL);
    CHECK_EQ_STR(cfgread_upload_refusal(CFGREAD_URL), "Endpoint unreadable - set it again");
    CHECK_EQ_STR(cfgread_upload_refusal(CFGREAD_URL | CFGREAD_KEY), "Endpoint unreadable - set it again");
    CHECK_EQ_STR(cfgread_upload_refusal(CFGREAD_KEY), "API key unreadable - set it again");
    /* The rest have harmless defaults: auto language, the US layout, the default model at the stored endpoint */
    CHECK(cfgread_upload_refusal(CFGREAD_SSID | CFGREAD_PASS | CFGREAD_MODEL | CFGREAD_LANG | CFGREAD_LAYOUT |
                                 CFGREAD_NAME) == NULL);
    for (unsigned m = 0; m <= ALL; m++) {
        CHECK((cfgread_upload_refusal(m) != NULL) == ((m & (CFGREAD_URL | CFGREAD_KEY)) != 0));
        /* Whatever a load marks, an unreadable endpoint is never uploaded to */
        if (m & CFGREAD_URL) CHECK(cfgread_upload_refusal(cfgread_withhold(m)) != NULL);
    }

    /* --- a save: an unreadable value stays stored until the field is given one --- */
    CHECK(cfgread_save_keeps(CFGREAD_URL, CFGREAD_URL, ""));
    CHECK(!cfgread_save_keeps(CFGREAD_URL, CFGREAD_URL, "http://10.0.0.2:8000/v1/audio/transcriptions"));
    CHECK(!cfgread_save_keeps(CFGREAD_KEY, CFGREAD_URL, ""));
    CHECK(!cfgread_save_keeps(0, CFGREAD_KEY, ""));
    CHECK(cfgread_save_keeps(ALL, CFGREAD_LAYOUT, ""));
    CHECK(!cfgread_save_keeps(ALL, CFGREAD_LAYOUT, "de"));

    /* --- a save from the settings page --- */
    /* Nothing unreadable: nothing to keep, whatever the page left alone */
    CHECK_EQ_INT(cfgread_page_keeps(0, CFGREAD_PASS | CFGREAD_KEY), 0);
    /* An unreadable password or key the page left empty stays stored */
    CHECK_EQ_INT(cfgread_page_keeps(CFGREAD_PASS | CFGREAD_KEY, CFGREAD_PASS | CFGREAD_KEY), CFGREAD_PASS | CFGREAD_KEY);
    /* One the page sent a value for, or asked to delete, is not kept */
    CHECK_EQ_INT(cfgread_page_keeps(CFGREAD_PASS | CFGREAD_KEY, CFGREAD_PASS), CFGREAD_PASS);
    CHECK_EQ_INT(cfgread_page_keeps(CFGREAD_PASS | CFGREAD_KEY, 0), 0);
    /* The page always names an endpoint: the fields it does not keep are never kept, the endpoint included */
    CHECK_EQ_INT(cfgread_page_keeps(CFGREAD_URL | CFGREAD_MODEL | CFGREAD_LANG, CFGREAD_PASS | CFGREAD_KEY), 0);
    /* A key withheld (or unreadable) with an unreadable endpoint does not go over to the endpoint the page names */
    CHECK_EQ_INT(cfgread_page_keeps(cfgread_withhold(CFGREAD_URL), CFGREAD_KEY), 0);
    CHECK_EQ_INT(cfgread_page_keeps(CFGREAD_URL | CFGREAD_KEY | CFGREAD_PASS, CFGREAD_KEY | CFGREAD_PASS), CFGREAD_PASS);
    for (unsigned m = 0; m <= ALL; m++) {
        for (unsigned kept = 0; kept <= ALL; kept++) {
            const unsigned k = cfgread_page_keeps(m, kept);
            CHECK_EQ_INT(k & ~(m & kept), 0);
            if (m & CFGREAD_URL) CHECK_EQ_INT(k & CFGREAD_KEY, 0);
        }
    }
})
