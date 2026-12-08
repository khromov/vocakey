#include "core/sleepgate.h"
#include "test_util.h"

/* On its battery, the screen black, nothing held, no computer ever seen: the
 * state that sleeps. */
static sleepgate_in_t dark(void)
{
    sleepgate_in_t in = {.dark = true, .usb_bus_ms = UINT32_MAX};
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
        /* A computer the USB stack still believes in, from before the cable was pulled, is nobody */
        in.usb_host = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
        /* ...however long ago the power went */
        in.usb_power_ms = 100;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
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

    /* --- a computer has the keyboard: awake, for as long as it does --- */
    {
        sleepgate_in_t in = cable(10);
        in.usb_host = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        CHECK(!sleepgate_quiet(&in));
        in.usb_power_ms = SLEEPGATE_USB_SETTLE_MS;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        in.usb_power_ms = UINT32_MAX;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
        /* The cable pulled: asleep at once */
        in.usb_power = false;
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
        /* A computer after all (the charger was a hub whose computer woke up): awake again */
        in.usb_host = true;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_USB_HOST);
    }

    /* --- a computer lets go of the keyboard with the cable in (it resets the bus as it wakes): awake for as long as
     * new power would be, for it to configure the keyboard again --- */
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
        /* It did not: the cable is a charger's after all */
        in.usb_host = false;
        in.usb_bus_ms = SLEEPGATE_USB_SETTLE_MS;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
        /* The cable pulled a moment after the computer let go: nothing to wait for */
        in.usb_bus_ms = 10;
        in.usb_power = false;
        CHECK_EQ_INT(sleepgate(&in), SLEEPGATE_SLEEP);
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

    /* --- every answer has a name for the log --- */
    for (int why = SLEEPGATE_SLEEP; why <= SLEEPGATE_HELD; why++) {
        CHECK(sleepgate_name((sleepgate_t)why)[0] != '?');
    }
    CHECK(sleepgate_name((sleepgate_t)99)[0] == '?');
})
