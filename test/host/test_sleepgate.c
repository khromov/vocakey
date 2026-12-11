#include "core/sleepgate.h"
#include "test_util.h"

/* Battery saver on, on its battery, the screen black, nothing held, no
 * computer ever seen: the state that sleeps. */
static sleepgate_in_t dark(void)
{
    sleepgate_in_t in = {.saver = true, .dark = true, .usb_bus_ms = UINT32_MAX};
    return in;
}

/* The same on a cable whose power came `ms` ago. */
static sleepgate_in_t cable(uint32_t ms)
{
    sleepgate_in_t in = dark();
    in.usb_power    = true;
    in.usb_power_ms = ms;
    return in;
}

TEST_MAIN("sleepgate", {
    /* --- on the battery --- */
    {
        sleepgate_in_t in = dark();
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
        CHECK(sleepgate_quiet(&in));
        /* How long ago the power went does not matter */
        in.usb_power_ms = 100;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
    }

    /* --- Battery saver off (the default): never, and never quiet, whatever else holds --- */
    {
        sleepgate_in_t in = dark();
        in.saver = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_OFF);
        CHECK(!sleepgate_quiet(&in));
        /* Nothing set at all: what the gate holds before it is told anything */
        in = (sleepgate_in_t){0};
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_OFF);
        CHECK(!sleepgate_quiet(&in));
        /* Every combination of the rest, at each side of the wait after new power and after a computer showed */
        static const uint32_t MS[] = {0, SLEEPGATE_USB_SETTLE_MS - 1, SLEEPGATE_USB_SETTLE_MS, UINT32_MAX};
        int asked = 0, slept_on = 0;
        for (int bits = 0; bits < 32; bits++) {
            for (int p = 0; p < 4; p++) {
                for (int b = 0; b < 4; b++) {
                    in = (sleepgate_in_t){
                        .dark         = bits & 1,
                        .held         = bits & 2,
                        .usb_host     = bits & 4,
                        .usb_power    = bits & 8,
                        .usb_ignored  = bits & 16,
                        .usb_power_ms = MS[p],
                        .usb_bus_ms   = MS[b],
                    };
                    const bool off = sleepgate(&in) == SLEEPGATE_OFF && !sleepgate_quiet(&in);
                    /* ...and switched on, the same inputs get the answer they always got: never this one */
                    in.saver = true;
                    asked += off && sleepgate(&in) != SLEEPGATE_OFF;
                    slept_on += sleepgate(&in) == SLEEPGATE_SLEEP;
                }
            }
        }
        CHECK_EQ_INT(asked, 32 * 4 * 4);
        CHECK(slept_on > 0);
    }

    /* --- lit or dimmed: never, whatever else holds --- */
    {
        sleepgate_in_t in = dark();
        in.dark = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_LIT);
        CHECK(!sleepgate_quiet(&in));
        in = cable(60000);
        in.dark = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_LIT);
        in.usb_host = in.held = in.usb_ignored = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_LIT);
        CHECK(!sleepgate_quiet(&in));
    }

    /* --- a computer has the keyboard: awake, for as long as the caller says it does --- */
    {
        sleepgate_in_t in = cable(10);
        in.usb_host = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        CHECK(!sleepgate_quiet(&in));
        in.usb_power_ms = SLEEPGATE_USB_SETTLE_MS;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        in.usb_power_ms = UINT32_MAX;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        /* One reading of the power chip that says "no power" (a dip, a read that failed, the reading taken a moment
         * before the cable went in) is not the cable pulled: the computer is still there, and still polling */
        in.usb_power = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        CHECK(!sleepgate_quiet(&in));
        /* The caller is sure the cable is out, and lets go of the computer: asleep */
        in.usb_host = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
    }

    /* --- a charger: power on the cable and no computer. Awake while one might still enumerate, then asleep --- */
    {
        sleepgate_in_t in = cable(0);
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_NEW);
        CHECK(!sleepgate_quiet(&in));
        in.usb_power_ms = SLEEPGATE_USB_SETTLE_MS - 1;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_NEW);
        in.usb_power_ms = SLEEPGATE_USB_SETTLE_MS;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
        CHECK(sleepgate_quiet(&in));
        in.usb_power_ms = UINT32_MAX;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
        /* A computer after all (the charger was a hub whose computer woke up): awake from its first sign on the bus,
         * through the enumeration, and for as long as it has the keyboard */
        in.usb_bus_ms = 0;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_NEW);
        in.usb_bus_ms = 300;
        in.usb_host   = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        in.usb_bus_ms = UINT32_MAX;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
    }

    /* --- a computer showed on the bus (a reset, a request; or it let go of the keyboard, as one that resets the bus
     * on waking does): awake for as long as new power would be, for it to configure the keyboard --- */
    {
        sleepgate_in_t in = cable(3600000);
        in.usb_bus_ms = 0;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_NEW);
        CHECK(!sleepgate_quiet(&in));
        in.usb_bus_ms = SLEEPGATE_USB_SETTLE_MS - 1;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_NEW);
        /* It did */
        in.usb_host = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        /* It did not, and went quiet: the cable is a charger's after all */
        in.usb_host   = false;
        in.usb_bus_ms = SLEEPGATE_USB_SETTLE_MS;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
        /* A computer on the bus is a computer, whatever the power chip's last reading says of the cable (the reading
         * can be half a second old, and the computer is quicker than that) */
        in.usb_bus_ms = 10;
        in.usb_power  = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_NEW);
        /* The measuring window ignores this too */
        in.usb_power = in.usb_ignored = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
    }

    /* --- a button: no sleep, but still quiet (the press may be a bounce, and lights the screen if it is not) --- */
    {
        sleepgate_in_t in = dark();
        in.held = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_HELD);
        CHECK(sleepgate_quiet(&in));
        in = cable(SLEEPGATE_USB_SETTLE_MS);
        in.held = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_HELD);
        CHECK(sleepgate_quiet(&in));
        /* Behind a computer, the computer is the reason, and it is not quiet */
        in.usb_host = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        CHECK(!sleepgate_quiet(&in));
        in = cable(0);
        in.held = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_NEW);
    }

    /* --- a bring-up build's measuring window: the cable and its computer are taken for a charger's --- */
    {
        sleepgate_in_t in = cable(10);
        in.usb_host = in.usb_ignored = true;
        in.usb_bus_ms = 0;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
        CHECK(sleepgate_quiet(&in));
        in.held = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_HELD);
        in.held = false;
        in.dark = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_LIT);
        /* Nothing to ignore on the battery */
        in = dark();
        in.usb_ignored = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
    }

    /* --- a sign of a computer on the bus: a request always is one, a reset once --- */
    {
        bool spent = false;
        /* A computer turns up on a cable that had power all along: its reset, then its requests */
        CHECK(sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
        CHECK(spent);
        CHECK(sleepgate_bus(SLEEPGATE_BUS_TALK, &spent));
        CHECK(!spent);
        CHECK(sleepgate_bus(SLEEPGATE_BUS_TALK, &spent));
        /* ...and it resets the bus again (as it wakes up): believed again, since it has talked in between */
        CHECK(sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
        /* Resets with nothing said after them are not a computer: the first counted, the rest do not */
        CHECK(!sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
        CHECK(!sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
        CHECK(spent);
        /* A request is believed whatever came before it, and makes the next reset count */
        CHECK(sleepgate_bus(SLEEPGATE_BUS_TALK, &spent));
        CHECK(sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
        CHECK(!sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
        /* The cable out and in again (the caller clears it when the power comes): one more */
        spent = false;
        CHECK(sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
        CHECK(!sleepgate_bus(SLEEPGATE_BUS_RESET, &spent));
    }

    /* --- "a computer has the keyboard": kept through one bad reading of the cable's power, let go of at two --- */
    {
        sleepgate_host_t h = {0};
        sleepgate_host_power(&h, true);
        sleepgate_host_configured(&h, true);
        CHECK(h.host);
        /* One reading without power (a dip, a read that failed): still there. Power again: the count starts over */
        sleepgate_host_power(&h, false);
        CHECK(h.host);
        sleepgate_host_power(&h, true);
        sleepgate_host_power(&h, false);
        CHECK(h.host);
        /* Two in a row: the cable is out, though the USB stack still says "configured" */
        sleepgate_host_power(&h, false);
        CHECK(!h.host);
        CHECK_EQ_INT(h.absent, SLEEPGATE_UNPLUG_LOOKS);
        /* On the battery from here: the count stays where it is */
        for (int i = 0; i < 300; i++) {
            sleepgate_host_power(&h, false);
        }
        CHECK_EQ_INT(h.absent, SLEEPGATE_UNPLUG_LOOKS);

        /* The cable goes into a computer, which configures the keyboard before the power chip has been read again:
         * the looks from before do not count against it. One stale reading after it, and it is kept... */
        sleepgate_host_configured(&h, true);
        CHECK_EQ_INT(h.absent, 0);
        sleepgate_host_power(&h, false);
        CHECK(h.host);
        sleepgate_host_power(&h, true);
        CHECK(h.host);
        CHECK_EQ_INT(h.absent, 0);

        /* ...and the case that lost it: exactly one look without power (the cable out for a moment, or one tick on
         * the battery after the start), then a computer, then one more stale reading. A computer configures a
         * keyboard once: cleared here, the flag would stay wrong for as long as that computer has it */
        h = (sleepgate_host_t){0};
        sleepgate_host_power(&h, false);
        CHECK_EQ_INT(h.absent, 1);
        sleepgate_host_configured(&h, true);
        sleepgate_host_power(&h, false);
        CHECK(h.host);
        sleepgate_host_power(&h, true);
        CHECK(h.host);
        /* A real unplug after that still takes two looks, no more */
        sleepgate_host_power(&h, false);
        CHECK(h.host);
        sleepgate_host_power(&h, false);
        CHECK(!h.host);

        /* The computer lets go of the keyboard itself: gone at once, and the count is not its business */
        h = (sleepgate_host_t){0};
        sleepgate_host_power(&h, true);
        sleepgate_host_configured(&h, true);
        sleepgate_host_power(&h, false);
        sleepgate_host_configured(&h, false);
        CHECK(!h.host);
        CHECK_EQ_INT(h.absent, 1);
        /* ...and takes it again */
        sleepgate_host_configured(&h, true);
        CHECK(h.host);
        CHECK_EQ_INT(h.absent, 0);
    }

    /* --- Wi-Fi's power saving: the upload wins, the quiet listens to fewer beacons, the rest is as it was --- */
    CHECK_EQ_INT(sleepgate_wifi(false, false, false, 3), SLEEPGATE_WIFI_DTIM);
    CHECK_EQ_INT(sleepgate_wifi(false, true, false, 3), SLEEPGATE_WIFI_LISTEN);
    CHECK_EQ_INT(sleepgate_wifi(false, true, false, 10), SLEEPGATE_WIFI_LISTEN);
    CHECK_EQ_INT(sleepgate_wifi(true, false, false, 3), SLEEPGATE_WIFI_AWAKE);
    CHECK_EQ_INT(sleepgate_wifi(true, true, false, 3), SLEEPGATE_WIFI_AWAKE); /* an upload in the quiet: awake */
    /* Somebody at the settings page: every beacon while they are, quiet or not */
    CHECK_EQ_INT(sleepgate_wifi(false, true, true, 3), SLEEPGATE_WIFI_DTIM);
    CHECK_EQ_INT(sleepgate_wifi(false, false, true, 3), SLEEPGATE_WIFI_DTIM);
    CHECK_EQ_INT(sleepgate_wifi(true, true, true, 3), SLEEPGATE_WIFI_AWAKE);
    /* An interval of 0 or 1 is every beacon: the quiet then changes nothing */
    CHECK_EQ_INT(sleepgate_wifi(false, true, false, 0), SLEEPGATE_WIFI_DTIM);
    CHECK_EQ_INT(sleepgate_wifi(false, true, false, 1), SLEEPGATE_WIFI_DTIM);
    CHECK_EQ_INT(sleepgate_wifi(true, true, false, 0), SLEEPGATE_WIFI_AWAKE);
    /* Every combination: it has no memory, so the order the askers came in cannot matter. Fewer beacons only in
     * the quiet with nobody at the page and no upload; never anything but the default without the quiet or an
     * upload */
    for (int m = 0; m < 8; m++) {
        const bool upload = m & 1, quiet = m & 2, page = m & 4;
        const sleepgate_wifi_t w = sleepgate_wifi(upload, quiet, page, 3);
        CHECK(upload ? w == SLEEPGATE_WIFI_AWAKE
                     : quiet && !page ? w == SLEEPGATE_WIFI_LISTEN : w == SLEEPGATE_WIFI_DTIM);
    }

    /* --- every answer has a name for the log --- */
    for (int why = SLEEPGATE_SLEEP; why <= SLEEPGATE_HELD; why++) {
        CHECK(sleepgate_name((sleepgate_t)why)[0] != '?');
    }
    CHECK(sleepgate_name((sleepgate_t)99)[0] == '?');
})
