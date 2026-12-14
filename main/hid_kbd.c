#include "hid_kbd.h"

#include <string.h>

#include "app_sm.h"
#include "ble_kbd.h"
#include "core/btstack.h"
#include "core/keymap.h"
#include "core/pace.h"
#include "core/phrases.h"
#include "core/sleepgate.h"
#include "core/typeplan.h"
#include "core/textnorm.h"
#include "core/updreq.h"
#include "diagnostics.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psram_task.h"
#include "sleep_gate.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/rtc_cntl_struct.h"
#include "stt_client.h"
#include "ui.h"

static const char *TAG = "hid";

/* Sized from the transcript cap so a max-length dictation is never cut here,
 * or from the phrases' space, which one phrase may fill, whichever is larger;
 * lives in PSRAM because internal RAM is the scarce resource. */
#define TYPE_CAP (STT_TRANSCRIPT_CAP > PHRASES_BYTES_MAX + 1 ? STT_TRANSCRIPT_CAP : PHRASES_BYTES_MAX + 1)

/* The typing task does one of four things per wake-up. s_op says which; it is
 * set before the notify and read once at the top of the loop, so a single
 * writer at a time is guaranteed by the state machine that drives it. */
typedef enum { OP_TYPE, OP_SEND, OP_UNDO, OP_PHRASE } hid_op_t;

static char *s_text; /* TYPE_CAP bytes, allocated on first use (text_buf()) */
static TaskHandle_t s_task;
static volatile bool s_abort;
static volatile hid_op_t s_op;
static uint8_t s_send_mod, s_send_key; /* the chord OP_SEND and OP_PHRASE strike */
static int s_undo_chars;               /* the Backspaces OP_UNDO strikes */

/* What the last OP_TYPE put on screen, and over which link: written by the
 * typing task before it posts EV_TYPE_DONE, read by the state machine after
 * it. */
static int s_last_typed_units;
static hid_link_t s_last_typed_link; /* where the text Send and Undo act on landed */

/* Which host an operation goes to, and over which link (hid_kbd_link()).
 * Chosen once at the start of each operation and held to the end, so a
 * dictation never straddles two machines. */
static hid_host_t s_host;
static hid_link_t s_link;
static bool s_held; /* the last report that went out had a key or modifier down */

/* Enumerations by a USB host since boot, counted by TinyUSB's task: what
 * makes the cable moved to another computer a new link. */
static volatile uint32_t s_usb_mounts;

/* USB: the least time between two reports, counted from the one before
 * (usb_send()). */
#define KEY_MS CONFIG_VOCAKEY_KEY_INTERVAL_MS

/* What decides the host: the Bluetooth switch, and power on the USB cable. */
static volatile bool s_bluetooth = true;
static volatile bool s_usb_power = true;

/* A computer has the keyboard on the cable (hid_kbd_usb_host()): one
 * configured it, and the cable has not been without power since. Set and
 * cleared by TinyUSB's task as a host configures the keyboard or lets go of
 * it. Cleared by the state machine's task too, but only once the cable is
 * surely out: after an unplug TinyUSB still says "mounted", of a computer
 * that is gone, and a host configures the keyboard once, so a flag cleared on
 * a wrong reading would stay wrong for as long as that computer has it.
 *
 * The flag, and the looks at the cable's power in a row that found none
 * (hid_kbd_set_usb_power()): one is not an unplug, SLEEPGATE_UNPLUG_LOOKS of
 * them, half a second apart, are. core/sleepgate.h keeps both and says why
 * the count starts over when a computer configures the keyboard. The two
 * tasks are on two cores, so every use is under s_usb_host_mux: a computer
 * that arrives while the other task is about to call the cable pulled is
 * either counted out first and then set, or set first and then not counted
 * out. */
static sleepgate_host_t s_usb_host;
static portMUX_TYPE s_usb_host_mux = portMUX_INITIALIZER_UNLOCKED;

/* Set at boot, before the typing task exists, and by the state machine when
 * the settings change, which it applies only in a quiet state (sm_is_quiet()),
 * when no dictation is being typed. (The bring-up `kbd type` bench types
 * outside the state machine; don't save settings during it.) */
static const keymap_layout_t *s_layout = &keymap_us;

static void type_task(void *arg);

#if CONFIG_VOCAKEY_ENABLE_HID

#include "device/dcd.h" /* DCD_EVENT_*, for tud_event_hook_cb() */
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"

#define HID_RID_KBD 1
/* If the endpoint never frees up, the host is gone or wedged. */
#define READY_TIMEOUT_MS 500

/* ------------------------------------------------------------ descriptors */

static const uint8_t s_hid_report_desc[] = {TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(HID_RID_KBD))};
/* TinyUSB's keyboard declares its key array 0-255 (HID_USAGE_MAX_N/HID_LOGICAL_MAX_N(255, 2)). */
_Static_assert(HID_KEYCODE_MAX == 255, "TUD_HID_REPORT_DESC_KEYBOARD's key range is not HID_KEYCODE_MAX");

/* How far the console's current line has matched the request (console_rx). */
static updreq_t s_updreq;

/* A host configuring us (SET_CONFIGURATION) is a new link, even if
 * tud_mounted() never looked false to anyone polling in between: a cable
 * moved quickly, or a KVM that re-enumerates the devices it switches. (One
 * that emulates them for each computer never tells us, and cannot be told
 * apart.) Losing the configuration counts too, so that the old count cannot
 * outlive the old link. */
static void usb_event(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    if (event->id == TINYUSB_EVENT_ATTACHED || event->id == TINYUSB_EVENT_DETACHED) {
        /* Whatever the power chip last said of the cable: a computer that
         * configures the keyboard is on it. The gate is told at once, not at
         * the state machine's next look (tud_event_hook_cb() has told it of
         * the requests before this one, too). */
        portENTER_CRITICAL_SAFE(&s_usb_host_mux);
        sleepgate_host_configured(&s_usb_host, event->id == TINYUSB_EVENT_ATTACHED);
        portEXIT_CRITICAL_SAFE(&s_usb_host_mux);
        sleep_gate_usb_seen(true);
        s_usb_mounts++;
        /* A line half written by one computer is not finished by the next
         * one's line ending (console_rx, on this same task). */
        updreq_init(&s_updreq);
    }
}

/* TinyUSB's own hook for everything its controller reports, from the
 * interrupt handler: a reset of the bus or a request (SETUP) is a computer on
 * the cable, now. The sleep gate is told at once and keeps the chip awake for
 * the few seconds an enumeration takes: without that, a chip that happened to
 * be awake for the computer's first request would be asleep for its second
 * (USB does not run in light sleep), until the state machine next looked.
 * A request is only ever a computer's; a reset is believed once
 * (core/sleepgate.h). Not a resume: it is of a computer that has the keyboard
 * already, for which the chip is awake anyway. Nothing for the reports the
 * keyboard itself sends. */
void tud_event_hook_cb(uint8_t rhport, uint32_t eventid, bool in_isr)
{
    (void)rhport;
    (void)in_isr;
    if (eventid == DCD_EVENT_SETUP_RECEIVED) {
        sleep_gate_usb_seen(true);
    } else if (eventid == DCD_EVENT_BUS_RESET) {
        sleep_gate_usb_seen(false);
    }
}

/* What the computer writes to the console. The log goes out there, but nothing
 * that comes in is read as a command (whatever computer the keyboard is plugged
 * into could write it), except the one line core/updreq.h knows: a request to
 * restart into the bootloader, which the screen then puts to the person at the
 * device (ui_ask_update). Everything else is read and dropped. On the TinyUSB
 * task. */
static void console_rx(int itf, cdcacm_event_t *event)
{
    (void)event;
    uint8_t buf[64];
    size_t n = 0;
    bool asked = false;
    while (tinyusb_cdcacm_read((tinyusb_cdcacm_itf_t)itf, buf, sizeof(buf), &n) == ESP_OK && n > 0) {
        asked |= updreq_feed(&s_updreq, buf, n);
    }
    if (asked) {
        ESP_LOGI(TAG, "the computer asks to restart into the bootloader");
        ui_ask_update();
    }
}

enum { ITF_NUM_CDC = 0, ITF_NUM_CDC_DATA, ITF_NUM_HID, ITF_NUM_TOTAL };

#define EPNUM_CDC_NOTIF 0x81
#define EPNUM_CDC_OUT   0x02
#define EPNUM_CDC_IN    0x82
#define EPNUM_HID       0x83

#define CFG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN)

static const uint8_t s_cfg_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CFG_TOTAL_LEN, 0, 100),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 4, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
    /* bInterval 5: the host asks for a report at least once every 5 ms. Computers
     * round that down to a power of two, so most ask every 4 ms. The host
     * takes one report per poll and a keystroke is two (press, release), so
     * this is what bounds typing speed: 8 ms per character at 4 ms. No pace
     * can drop a key: usb_send() hands a report over only once the host has
     * taken the one before. */
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, 5, false, sizeof(s_hid_report_desc), EPNUM_HID, 16, 5),
};

static const tusb_desc_device_t s_desc_device = {
    .bLength         = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB          = 0x0200,
    /* Composite device: the host must read the IAD to find both interfaces. */
    .bDeviceClass    = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor        = 0x303A, /* Espressif */
    .idProduct       = 0x4004,
    .bcdDevice       = 0x0100,
    .iManufacturer   = 1,
    .iProduct        = 2,
    .iSerialNumber   = 3,
    .bNumConfigurations = 1,
};

static const char *s_str_desc[] = {
    (const char[]){0x09, 0x04}, /* 0: English (US) */
    "VocaKey",                  /* 1 */
    "VocaKey Keyboard",         /* 2 */
    "000001",                   /* 3 */
    "VocaKey Console",          /* 4: CDC */
    "VocaKey Keyboard",         /* 5: HID */
};

/* TinyUSB calls these from its own task. */
const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_hid_report_desc;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    /* The host telling us about Caps Lock and friends. We do not care. */
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)bufsize;
}

/* A host has enumerated us, and the cable is still in: on a board that keeps
 * running on its battery, tud_mounted() alone stays true after an unplug. */
static bool usb_up(void) { return tud_mounted() && s_usb_power; }

/* ---------------------------------------------------------------- sending */

/* The typing task is the ONLY caller of tud_hid_*. Two tasks racing into the
 * HID endpoint is a documented crash (espressif/esp-idf#9691); one writer,
 * guarded by tud_hid_ready(), removes the race by construction. Polled once
 * per tick: the endpoint the host has emptied is seen at most 1 ms late, and
 * the next report still makes the host's next poll, so waking from
 * tud_hid_report_complete_cb() instead would gain nothing. */
static bool usb_wait_ready(void)
{
    for (int i = 0; i < READY_TIMEOUT_MS; i++) {
        if (!tud_mounted()) {
            return false;
        }
        if (tud_hid_ready()) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    ESP_LOGW(TAG, "HID endpoint never became ready");
    return false;
}

/* When the last report went out. Only the typing task touches it, and it
 * carries over from one operation to the next: a Send right after the typing
 * keeps the same distance. */
static pace_t s_usb_pace;
_Static_assert(sizeof(TickType_t) == sizeof(uint32_t), "pace_t counts 32-bit ticks");

/* One report, as soon as the host and KEY_MS both allow. The host takes one
 * report per poll, and waiting for it to take the one before sends one per
 * poll, never more. KEY_MS is a floor on top of that, counted from the report
 * before rather than slept after it, so it overlaps the wait for the poll
 * instead of adding to it: it only sets the pace on a host that polls more
 * often than every KEY_MS. It is counted in 1 ms ticks: a report goes out on
 * the KEY_MS-th tick after the one the report before went out in, KEY_MS - 1
 * to KEY_MS ms after it, so at 4 it is ready before a 4 ms host's next poll
 * (test/host/test_pace.c models this). */
static bool usb_send(uint8_t mod, uint8_t key)
{
    const uint32_t wait = pace_wait(&s_usb_pace, xTaskGetTickCount(), pdMS_TO_TICKS(KEY_MS));
    if (wait > 0) {
        vTaskDelay(wait);
    }
    if (!usb_wait_ready()) {
        return false;
    }
    uint8_t kc[6] = {key, 0, 0, 0, 0, 0};
    /* False if the endpoint was lost after the ready check (a suspend, an
     * unplug): then the report never left, and must not count as sent. */
    if (!tud_hid_keyboard_report(HID_RID_KBD, mod, kc)) {
        return false;
    }
    pace_sent(&s_usb_pace, xTaskGetTickCount());
    return true;
}

esp_err_t hid_kbd_start(void)
{
    /* esp_tinyusb 2.x: descriptors live in a nested struct, and the port and
     * task settings are explicit. The 1.x flat config does not compile here. */
    const tinyusb_config_t cfg = {
        .port = TINYUSB_PORT_FULL_SPEED_0,
        .phy  = {.skip_setup = false, .self_powered = false},
        .task = {.size = 4096, .priority = 5, .xCoreID = 0},
        .descriptor =
            {
                .device            = &s_desc_device,
                .string            = s_str_desc,
                .string_count      = sizeof(s_str_desc) / sizeof(s_str_desc[0]),
                .full_speed_config = s_cfg_desc,
            },
        .event_cb = usb_event,
    };
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&cfg), TAG, "tinyusb install");

    updreq_init(&s_updreq);
    const tinyusb_config_cdcacm_t acm = {.cdc_port = TINYUSB_CDC_ACM_0, .callback_rx = console_rx};
    ESP_RETURN_ON_ERROR(tinyusb_cdcacm_init(&acm), TAG, "cdc init");

    /* From here the log comes out of the composite CDC interface, not the
     * USB-Serial-JTAG port that just disappeared. Reattach your monitor. */
    ESP_RETURN_ON_ERROR(tinyusb_console_init(TINYUSB_CDC_ACM_0), TAG, "cdc console");

    /* Core 0, alongside the TinyUSB task itself. Its stack is in PSRAM
     * (psram_task.h): never start a flash operation (NVS...) from this task. */
    ESP_RETURN_ON_FALSE(
        task_create_psram_stack(type_task, "hid_type", 4096, NULL, 5, &s_task, 0) == pdPASS,
        ESP_FAIL, TAG, "task");

    ESP_LOGI(TAG, "USB composite up: HID keyboard + CDC console");
    return ESP_OK;
}

/* The S3 has one USB PHY, and TinyUSB took it for its own controller (USB-OTG)
 * by setting two bits in the RTC domain, which a restart does not clear. The
 * ROM bootloader talks over the other controller, USB-Serial-JTAG: so the
 * keyboard leaves the bus first (the computer sees it unplugged, cleanly), the
 * PHY goes back to hardware control, which gives it to USB-Serial-JTAG, and
 * the bootloader then comes up exactly as after BOOT held through a power-on. */
void hid_kbd_restart_to_bootloader(void)
{
    tud_disconnect();
    vTaskDelay(pdMS_TO_TICKS(100));
    RTCCNTL.usb_conf.sw_usb_phy_sel    = 0;
    RTCCNTL.usb_conf.sw_hw_usb_phy_sel = 0;
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    diag_note_update(); /* the start after the flash says "new firmware", not "froze" */
    esp_restart();
}

#else /* !CONFIG_VOCAKEY_ENABLE_HID */

/* Bring-up build: no TinyUSB, so the USB-Serial-JTAG console survives. Only
 * Bluetooth (if enabled) can type; with no host at all, transcripts are logged. */
static bool usb_up(void) { return false; }
static bool usb_send(uint8_t mod, uint8_t key) { (void)mod; (void)key; return false; }

/* Bring-up build: USB-Serial-JTAG has the PHY all along, and flashing it needs
 * no buttons anyway. Here for the screen's `ui ask update` (ui_debug.h). */
void hid_kbd_restart_to_bootloader(void)
{
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    diag_note_update();
    esp_restart();
}

esp_err_t hid_kbd_start(void)
{
    ESP_LOGW(TAG, "USB HID disabled (CONFIG_VOCAKEY_ENABLE_HID=n); typing over Bluetooth only");
    /* Stack in PSRAM, as in the USB build: no flash operation from this task. */
    return task_create_psram_stack(type_task, "hid_type", 4096, NULL, 5, &s_task, 0) == pdPASS
               ? ESP_OK
               : ESP_FAIL;
}

#endif

/* core/typeplan.c decides which reports a character becomes, including the
 * release frame that keeps "aa" from arriving as "a". This function only puts
 * them on the wire. */
static bool host_up(hid_host_t h)
{
    switch (h) {
    case HID_HOST_USB: return usb_up();
    case HID_HOST_BLE: return ble_kbd_ready();
    default:           return false;
    }
}

/* With Bluetooth switched on and a computer paired, typing goes over Bluetooth
 * and nowhere else, cable or no cable: which of two attached computers is
 * meant is not something the board can work out, and guessing from what
 * happens to be plugged in sent dictations to the wrong one, or to none.
 * Otherwise -- Bluetooth off, or on with nothing paired yet -- over USB. */
hid_host_t hid_kbd_host(void)
{
    /* The rule, with its tests, is core/btstack.h's. "Paired" holds while
     * the Bluetooth stack is down too (ble_kbd_bonded()): one that is
     * starting, or did not start, must not turn the text over to USB. */
    switch (btstack_typing(s_bluetooth, ble_kbd_bonded(), ble_kbd_ready(), usb_up())) {
    case BTSTACK_TYPE_BLE: return HID_HOST_BLE;
    case BTSTACK_TYPE_USB: return HID_HOST_USB;
    default:               return HID_HOST_NONE;
    }
}

static hid_link_t link_of(hid_host_t h)
{
    switch (h) {
    case HID_HOST_USB: return (hid_link_t)(s_usb_mounts << 2) | HID_HOST_USB;
    case HID_HOST_BLE: return (hid_link_t)(ble_kbd_connections() << 2) | HID_HOST_BLE;
    default:           return HID_LINK_NONE;
    }
}

static hid_host_t host_of(hid_link_t l) { return (hid_host_t)(l & 3u); }

hid_link_t hid_kbd_link(void) { return link_of(hid_kbd_host()); }

void hid_kbd_set_bluetooth(bool on) { s_bluetooth = on; }
void hid_kbd_set_usb_power(bool present)
{
    s_usb_power = present; /* typing over USB stops at the first look that finds none, as it always did */
    portENTER_CRITICAL(&s_usb_host_mux);
    sleepgate_host_power(&s_usb_host, present);
    portEXIT_CRITICAL(&s_usb_host_mux);
}

bool hid_kbd_usb_host(void)
{
    portENTER_CRITICAL(&s_usb_host_mux);
    const sleepgate_host_t now = s_usb_host;
    portEXIT_CRITICAL(&s_usb_host_mux);
#if CONFIG_VOCAKEY_ENABLE_HID
    return now.host;
#else
    /* A bring-up build is on a computer's cable whenever it is on one at
     * all: its console. Whether that computer is listening just now is not
     * asked (usb_serial_jtag_is_connected() would say). Light sleep switches
     * the console's USB pad off for as long as it lasts, and a computer that
     * sees the port come and go every few tens of milliseconds gives up on
     * it; if the chip then took the computer for gone and slept on, the
     * port would never come back. Seen on the board, after a measuring
     * window of seven minutes. So: the cable has power, by the same count
     * that makes an unplug above. */
    return now.absent < SLEEPGATE_UNPLUG_LOOKS;
#endif
}

static const char *host_name(hid_host_t h)
{
    return h == HID_HOST_USB ? "USB" : h == HID_HOST_BLE ? "Bluetooth" : "no host";
}

/* When the last Bluetooth report went out (only the typing task touches it),
 * as s_usb_pace is for USB. */
static pace_t s_ble_pace;

/* One report over Bluetooth, as soon as the connection interval allows. A
 * report goes out at the host's next connection event, and macOS takes two
 * in an event, never more (measured: twelve handed over at once went out 1,
 * 2, 2, 2, 2, 2, 1 per event, at 15 ms and at 45 ms), so the floor is half the
 * interval the host chose (pace_ble_gap_ms()): one keystroke, a press and its
 * release, per event; 8 ms at macOS's 15 ms. Never more than the 12 ms it was
 * before it followed the interval, which is also the floor while the interval
 * is not known. Whatever the link does not carry in time (it skips the odd
 * event, and a longer interval is capped at 12 ms) waits in the stack, and
 * ble_kbd_send_report() holds the next report back while too much does.
 * Counted in ticks from the report before, like usb_send()'s. */
static bool ble_send(uint8_t mod, uint8_t key)
{
    const uint32_t gap  = pdMS_TO_TICKS(pace_ble_gap_ms(ble_kbd_conn_interval()));
    const uint32_t wait = pace_wait(&s_ble_pace, xTaskGetTickCount(), gap);
    if (wait > 0) {
        vTaskDelay(wait);
    }
    if (!ble_kbd_send_report(mod, key)) {
        return false;
    }
    pace_sent(&s_ble_pace, xTaskGetTickCount());
    return true;
}

/* One keyboard report to the operation's host, each link paced its own way. */
static bool send_frame(const hid_step_t *f)
{
    bool ok;
    switch (s_host) {
    case HID_HOST_USB: ok = usb_send(f->mod, f->key); break;
    case HID_HOST_BLE: ok = ble_send(f->mod, f->key); break;
    default:           ok = false; break;
    }
    if (ok) {
        s_held = f->mod != 0 || f->key != 0;
    }
    return ok;
}

static bool emit(uint32_t codepoint, size_t *skipped)
{
    hid_frames_t plan;
    if (typeplan_char(s_layout, codepoint, &plan) == KEYMAP_SKIPPED) {
        (*skipped)++;
        return true; /* dropped, not fatal */
    }
    for (uint8_t i = 0; i < plan.n; i++) {
        if (!send_frame(&plan.frames[i])) {
            return false;
        }
    }
    return true;
}

/* Types `s` a character at a time into the operation's host. False if it was
 * cut short (an abort, the host gone, a report that did not go out); the
 * caller reports that. *chars: the codepoints read, *skipped: those the
 * layout cannot type, which typed nothing. */
static bool type_chars(const char *s, size_t *chars, size_t *skipped)
{
    const size_t len = strlen(s);
    size_t i = 0;
    *chars = *skipped = 0;

    while (i < len) {
        if (s_abort || !host_up(s_host)) {
            ESP_LOGW(TAG, "typing aborted at byte %u/%u", (unsigned)i, (unsigned)len);
            return false;
        }

        uint32_t cp;
        const size_t used = utf8_next(s + i, len - i, &cp);
        if (used == 0) {
            break;
        }
        i += used;
        (*chars)++;

        if (!emit(cp, skipped)) {
            return false;
        }
    }
    return true;
}

static void type_out(const char *s)
{
    size_t skipped = 0, chars = 0;

    s_last_typed_units = 0; /* until it has all landed */

    if (!type_chars(s, &chars, &skipped)) {
        app_sm_post(EV_TYPE_ABORT);
        return;
    }

    /* One backspace undoes one grapheme, so Undo counts characters that landed
     * on screen, not bytes or keystrokes: a skipped codepoint typed nothing,
     * and a dead-key accent is two strikes but a single character. */
    size_t units = chars - skipped;

#if CONFIG_VOCAKEY_TRAILING_SPACE
    /* Lets you dictate several phrases without them running together. Never
     * Enter: that would submit whatever form the cursor is sitting in -- Send
     * is the deliberate way to do that now. The space is part of what was
     * typed, so Undo must delete it too; and if it did not go out, whether it
     * landed is unknown, so this is typing cut short like any other. */
    if (!emit(' ', &skipped)) {
        app_sm_post(EV_TYPE_ABORT);
        return;
    }
    units++;
#endif

    s_last_typed_units = (int)units;
    s_last_typed_link  = s_link;

    if (skipped > 0) {
        ESP_LOGW(TAG, "%u characters could not be typed on the %s layout", (unsigned)skipped,
                 s_layout->name);
    }
    ESP_LOGI(TAG, "typed %u bytes (%u undoable characters) over %s", (unsigned)strlen(s),
             (unsigned)units, host_name(s_host));
    app_sm_post(EV_TYPE_DONE);
}

/* Send: one chord, held and released. Reports back with the typing events so
 * the state machine leaves ST_SENDING the same way it leaves ST_TYPING. */
static void send_chord(uint8_t mod, uint8_t key)
{
    const hid_step_t press   = {.mod = mod, .key = key};
    const hid_step_t release = {.mod = 0, .key = 0};
    if (s_abort || !send_frame(&press) || !send_frame(&release)) {
        ESP_LOGW(TAG, "send chord mod=0x%02x key=0x%02x aborted", mod, key);
        app_sm_post(EV_TYPE_ABORT);
        return;
    }
    ESP_LOGI(TAG, "sent chord mod=0x%02x key=0x%02x", mod, key);
    app_sm_post(EV_TYPE_DONE);
}

/* A phrase: its text, then the Send chord, over the one host the operation
 * picked, and reported back once, as a Send is. It is not Undo's: the chord
 * submits it, so what the last dictation left for Send and Undo
 * (s_last_typed_units, s_last_typed_link) is not touched -- the state machine
 * forgets that stack itself. No trailing space either: the chord follows. */
static void type_phrase(const char *s)
{
    size_t skipped = 0, chars = 0;
    if (!type_chars(s, &chars, &skipped)) {
        app_sm_post(EV_TYPE_ABORT);
        return;
    }
    if (skipped > 0) {
        ESP_LOGW(TAG, "%u characters of the phrase could not be typed on the %s layout",
                 (unsigned)skipped, s_layout->name);
    }
    ESP_LOGI(TAG, "typed a phrase (%u characters) over %s", (unsigned)(chars - skipped),
             host_name(s_host));
    send_chord(s_send_mod, s_send_key);
}

/* Cut short between a press and its release, a key stays down on the host,
 * which repeats it until the next report: a held Backspace goes on deleting.
 * So the release is tried again while the host is there, RELEASE_TRIES times
 * (each try waits up to half a second for the link: usb_wait_ready(),
 * ble_kbd_send_report()), long enough for a Bluetooth link that carries
 * nothing to be dropped (macOS: after 2 s), which lets go of the key on the
 * host's side. If it still has not gone out, s_held stays, and the next
 * operation sends it before anything else. */
#define RELEASE_TRIES 8

static void release_keys(void)
{
    const hid_step_t up = {.mod = 0, .key = 0};
    for (int i = 0; s_held && i < RELEASE_TRIES && host_up(s_host); i++) {
        (void)send_frame(&up);
    }
}

/* Undo: one Backspace per character the dictation being undone put on screen. */
static void undo_backspaces(void)
{
    const int n = s_undo_chars;
    const hid_step_t press   = {.mod = 0, .key = HID_KEY_BACKSPACE};
    const hid_step_t release = {.mod = 0, .key = 0};

    for (int k = 0; k < n; k++) {
        if (s_abort || !host_up(s_host)) {
            ESP_LOGW(TAG, "undo aborted at %d/%d", k, n);
            app_sm_post(EV_TYPE_ABORT);
            return;
        }
        if (!send_frame(&press) || !send_frame(&release)) {
            app_sm_post(EV_TYPE_ABORT);
            return;
        }
    }

    ESP_LOGI(TAG, "undid %d characters", n);
    app_sm_post(EV_TYPE_DONE);
}

static void type_task(void *arg)
{
    (void)arg;
    for (;;) {
        /* s_abort is cleared by whoever starts the operation, before the
         * notify, and not here: an abort that lands between the two belongs
         * to this operation. */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s_host = hid_kbd_host();
        s_link = link_of(s_host);

        if (s_host == HID_HOST_NONE) {
#if !CONFIG_VOCAKEY_ENABLE_HID
            /* Bring-up build with nobody paired: say what would have happened. */
            if (s_op == OP_TYPE) {
                ESP_LOGW(TAG, "no host; would have typed: \"%s\"", s_text);
                s_last_typed_units = 0; /* nothing landed, so nothing to undo */
                app_sm_post(EV_TYPE_DONE);
                continue;
            }
            if (s_op == OP_PHRASE) {
                ESP_LOGW(TAG, "no host; would have typed the phrase \"%s\", then mod=0x%02x key=0x%02x",
                         s_text, s_send_mod, s_send_key);
                app_sm_post(EV_TYPE_DONE);
                continue;
            }
#endif
            ESP_LOGW(TAG, "no host to type into");
            app_sm_post(EV_TYPE_ABORT);
            continue;
        }

        if (s_held) {
            ESP_LOGW(TAG, "a key is still down from the last operation; releasing it first");
            release_keys();
        }

        /* Send and Undo act on what was dictated into one machine. If the
         * last dictation went to a different one, Enter or a run of
         * backspaces here would land somewhere the user never dictated into.
         * Do nothing instead. */
        if ((s_op == OP_SEND || s_op == OP_UNDO) && s_link != s_last_typed_link) {
            ESP_LOGW(TAG, "last dictation went over another link (%s, now %s); ignoring %s",
                     host_name(host_of(s_last_typed_link)), host_name(s_host),
                     s_op == OP_SEND ? "Send" : "Undo");
            app_sm_post(EV_TYPE_DONE);
            continue;
        }

        /* Over Bluetooth the controller stays awake while this keys
         * (ble_kbd.h): until the last release has gone, below. */
        if (s_host == HID_HOST_BLE) {
            ble_kbd_keying(true);
        }

        switch (s_op) {
        case OP_SEND: send_chord(s_send_mod, s_send_key); break;
        case OP_UNDO: undo_backspaces(); break;
        case OP_PHRASE: type_phrase(s_text); break;
        case OP_TYPE:
        default:      type_out(s_text); break;
        }

        if (s_held) {
            ESP_LOGW(TAG, "operation ended with a key down; releasing it");
            release_keys();
            if (s_held) {
                ESP_LOGE(TAG, "the key could not be released; the next operation releases it first");
            }
        }
        if (s_host == HID_HOST_BLE) {
            ble_kbd_keying(false);
        }
    }
}

bool hid_kbd_mounted(void)
{
#if CONFIG_VOCAKEY_ENABLE_HID
    return hid_kbd_host() != HID_HOST_NONE;
#else
    return true; /* bring-up: record anyway; type_task logs what it would type */
#endif
}

void hid_kbd_set_layout(const char *name)
{
    const keymap_layout_t *l = keymap_by_name(name);
    if (l == NULL) {
        /* A device that types de-accented text beats one that cannot type. */
        ESP_LOGW(TAG, "unknown layout \"%s\"; typing with US", name ? name : "<null>");
        l = &keymap_us;
    }
    s_layout = l;
    ESP_LOGI(TAG, "typing with the %s layout", s_layout->name);
}

/* The text the typing task types, TYPE_CAP bytes of PSRAM, made on first use.
 * Only from the state machine's task, which never starts an operation while
 * one is running. */
static char *text_buf(void)
{
    if (s_text == NULL) {
        s_text = heap_caps_malloc(TYPE_CAP, MALLOC_CAP_SPIRAM);
    }
    return s_text;
}

esp_err_t hid_kbd_type(const char *utf8)
{
    if (s_task == NULL || utf8 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (text_buf() == NULL) {
        return ESP_ERR_NO_MEM;
    }
    snprintf(s_text, TYPE_CAP, "%s", utf8);
    /* Zero now, not when the typing task gets to it: a late EV_TYPE_DONE from
     * an operation aborted before this one must not read the last count. */
    s_last_typed_units = 0;
    s_op    = OP_TYPE;
    s_abort = false;
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

esp_err_t hid_kbd_send(uint8_t mod, uint8_t key)
{
    if (s_task == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_send_mod = mod;
    s_send_key = key;
    s_op       = OP_SEND;
    s_abort    = false;
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

esp_err_t hid_kbd_phrase(const char *utf8, uint8_t mod, uint8_t key)
{
    if (s_task == NULL || utf8 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (text_buf() == NULL) {
        return ESP_ERR_NO_MEM;
    }
    snprintf(s_text, TYPE_CAP, "%s", utf8);
    s_send_mod = mod;
    s_send_key = key;
    s_op       = OP_PHRASE;
    s_abort    = false;
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

bool hid_kbd_can_type(const char *utf8)
{
    return phrase_typeable(s_layout, utf8);
}

int hid_kbd_last_typed(hid_link_t *link)
{
    if (link != NULL) {
        *link = s_last_typed_link;
    }
    return s_last_typed_units;
}

esp_err_t hid_kbd_undo(int chars)
{
    if (s_task == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_undo_chars = chars;
    s_op    = OP_UNDO;
    s_abort = false;
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

void hid_kbd_abort(void) { s_abort = true; }
