#include "core/devname.h"
#include "test_util.h"

TEST_MAIN("devname", {
    char s[32];

    /* --- the hotspot's SSID as provisioning.c made it: "VocaKey-%02X%02X" of bytes 4 and 5 --- */
    {
        const uint8_t mac[6] = {0x24, 0x0A, 0xC4, 0x12, 0xA1, 0xB2};
        CHECK_EQ_INT(devname_format(mac, s, sizeof(s)), DEVNAME_LEN);
        CHECK_EQ_STR(s, "VocaKey-A1B2");
        CHECK_EQ_INT(strlen(s), DEVNAME_LEN);
    }
    /* Two hex digits a byte, leading zeros kept, upper case */
    {
        const uint8_t mac[6] = {0, 0, 0, 0, 0x0F, 0x00};
        devname_format(mac, s, sizeof(s));
        CHECK_EQ_STR(s, "VocaKey-0F00");
    }
    {
        const uint8_t mac[6] = {0, 0, 0, 0, 0xFF, 0xFE};
        devname_format(mac, s, sizeof(s));
        CHECK_EQ_STR(s, "VocaKey-FFFE");
    }
    {
        const uint8_t mac[6] = {0, 0, 0, 0, 0x5E, 0x1A};
        devname_format(mac, s, sizeof(s));
        CHECK_EQ_STR(s, "VocaKey-5E1A");
    }
    /* Every value of the two bytes: always DEVNAME_LEN, and the same as printf makes it */
    {
        int bad = 0;
        for (int v = 0; v < 65536; v++) {
            const uint8_t mac[6] = {1, 2, 3, 4, (uint8_t)(v >> 8), (uint8_t)v};
            char want[32];
            snprintf(want, sizeof(want), "VocaKey-%02X%02X", v >> 8, v & 255);
            if (devname_format(mac, s, sizeof(s)) != DEVNAME_LEN || strcmp(s, want) != 0) bad++;
        }
        CHECK_EQ_INT(bad, 0);
    }
    /* Only bytes 4 and 5 count */
    {
        const uint8_t a[6] = {0x00, 0x00, 0x00, 0x00, 0x12, 0x34};
        const uint8_t b[6] = {0xFF, 0xEE, 0xDD, 0xCC, 0x12, 0x34};
        char sa[DEVNAME_CAP], sb[DEVNAME_CAP];
        devname_format(a, sa, sizeof(sa));
        devname_format(b, sb, sizeof(sb));
        CHECK_EQ_STR(sa, sb);
    }

    /* --- room: exactly DEVNAME_CAP is enough; less writes no part of a name --- */
    {
        const uint8_t mac[6] = {0, 0, 0, 0, 0xA1, 0xB2};
        char exact[DEVNAME_CAP];
        memset(exact, 'x', sizeof(exact));
        CHECK_EQ_INT(devname_format(mac, exact, sizeof(exact)), DEVNAME_LEN);
        CHECK_EQ_STR(exact, "VocaKey-A1B2");
        char small[DEVNAME_CAP - 1];
        memset(small, 'x', sizeof(small));
        CHECK_EQ_INT(devname_format(mac, small, sizeof(small)), 0);
        CHECK_EQ_STR(small, "");
        CHECK(small[1] == 'x'); /* nothing past the terminator */
        char one = 'x';
        CHECK_EQ_INT(devname_format(mac, &one, 1), 0);
        CHECK(one == '\0');
        CHECK_EQ_INT(devname_format(mac, &one, 0), 0); /* writes nothing at all */
    }

    /* --- the sizes the firmware counts on --- */
    CHECK_EQ_INT(DEVNAME_LEN, 12);
    CHECK_EQ_INT(DEVNAME_CAP, 13);
    /* The whole name goes in the Bluetooth advertisement, which has room for 18 bytes of it (ble_kbd.c) */
    CHECK(DEVNAME_LEN <= 18);
    /* And it is a Wi-Fi SSID: at most 32 bytes, and the hotspot's buffer is PROV_AP_SSID_CAP (24) */
    CHECK(DEVNAME_CAP <= 24);
})
