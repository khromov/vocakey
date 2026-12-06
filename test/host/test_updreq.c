#include "core/updreq.h"
#include "test_util.h"

static updreq_t r;

/* s fed in one piece to a fresh matcher */
static bool whole(const char *s)
{
    updreq_init(&r);
    return updreq_feed(&r, (const uint8_t *)s, strlen(s));
}

TEST_MAIN("updreq", {
    /* --- the request, ended any way a terminal or a script ends a line --- */
    CHECK(whole("vocakey update\n"));
    CHECK(whole("vocakey update\r"));
    CHECK(whole("vocakey update\r\n"));
    /* After what came before it, once that line has ended */
    CHECK(whole("hello\nvocakey update\n"));
    CHECK(whole("\r\n\r\nvocakey update\n"));

    /* --- not ended yet: nothing --- */
    CHECK(!whole("vocakey update"));

    /* --- anything but exactly the line --- */
    CHECK(!whole("vocakey updat\n"));
    CHECK(!whole("vocakey updatee\n"));
    CHECK(!whole(" vocakey update\n"));
    CHECK(!whole("vocakey update \n"));
    CHECK(!whole("Vocakey update\n"));
    CHECK(!whole("vocakey  update\n"));
    CHECK(!whole("xvocakey update\n"));
    CHECK(!whole("vocakey\n"));
    CHECK(!whole("\n"));
    CHECK(!whole(""));
    /* The request inside a longer line is part of that line */
    CHECK(!whole("echo vocakey update\n"));
    CHECK(!whole("vocakey update; reboot\n"));
    /* A NUL in the middle is not skipped over */
    {
        const uint8_t nul[] = {'v', 'o', 'c', 'a', 'k', 'e', 'y', ' ', 0, 'u', 'p', 'd', 'a', 't', 'e', '\n'};
        updreq_init(&r);
        CHECK(!updreq_feed(&r, nul, sizeof(nul)));
    }

    /* --- a line far longer than any buffer: skipped to its end, and the next line counts --- */
    {
        static char big[5000];
        memset(big, 'v', sizeof(big) - 1);
        big[sizeof(big) - 1] = '\0';
        updreq_init(&r);
        CHECK(!updreq_feed(&r, (const uint8_t *)big, strlen(big)));
        CHECK(!updreq_feed(&r, (const uint8_t *)"vocakey update", 14)); /* still that long line */
        CHECK(updreq_feed(&r, (const uint8_t *)"\nvocakey update\n", 16));
    }

    /* --- in pieces, as USB packets bring it, down to a byte at a time --- */
    {
        const char *s = "junk\nvocakey update\r\n";
        updreq_init(&r);
        int seen = 0;
        for (size_t i = 0; s[i]; i++) seen += updreq_feed(&r, (const uint8_t *)&s[i], 1);
        CHECK_EQ_INT(seen, 1);
    }
    updreq_init(&r);
    CHECK(!updreq_feed(&r, (const uint8_t *)"vocakey up", 10));
    CHECK(updreq_feed(&r, (const uint8_t *)"date\n", 5));

    /* --- twice in one piece: asked (once is enough to say so) --- */
    CHECK(whole("vocakey update\nvocakey update\n"));

    /* --- every byte value, none of them a line ending, never matches --- */
    {
        uint8_t all[256];
        size_t n = 0;
        for (int b = 0; b < 256; b++)
            if (b != '\r' && b != '\n') all[n++] = (uint8_t)b;
        updreq_init(&r);
        CHECK(!updreq_feed(&r, all, n));
        CHECK(!updreq_feed(&r, (const uint8_t *)"\n", 1));
    }
})
