#include "radio_probe.h"

#if RADIO_PROBE

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble_kbd.h"
#include "driver/i2c_master.h"
#include "esp_netif.h"
#include "esp_phy_init.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/tcp.h"
#include "net_wifi.h"
#include "os/os_mbuf.h"

/* The linker hands these calls here first (-Wl,--wrap, main/CMakeLists.txt),
 * and __real_ is the function itself. */
void __real_esp_phy_enable(esp_phy_modem_t modem);
void __real_esp_phy_disable(esp_phy_modem_t modem);
void __real_esp_vhci_host_send_packet(uint8_t *data, uint16_t len);
int __real_ble_transport_to_hs_evt_impl(void *buf);
int __real_ble_transport_to_hs_acl_impl(struct os_mbuf *om);
esp_err_t __real_i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t *w, size_t n, int ms);
esp_err_t __real_i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t *w, size_t wn, uint8_t *r,
                                             size_t rn, int ms);

/* The bands a wake-up is counted in: by how long after the one before it
 * came, and by how long the radio then stayed on. The last band is whatever
 * is longer. */
#define BANDS 7
static const uint16_t GAP_MS[BANDS - 1] = {20, 60, 150, 250, 400, 1100};
static const uint16_t ON_MS[BANDS - 1]  = {3, 6, 12, 25, 60, 150};

/* Bluetooth's wake-ups that came one connection interval after the one
 * before, in runs: how many in a row. A link whose peripheral latency is
 * honoured wakes at every (latency + 1)th event, and each one that comes at
 * the very next event instead is one the latency did not save. The runs say
 * why. Ones and twos: an event that failed and was tried again at the next,
 * or a packet from the computer and its answer. A longer run: the controller
 * listening to every event until a change the computer announced takes
 * effect (a new channel map: measured on a Mac's link, about 30 events each,
 * several times a minute, and nearly all of the excess; docs/hardware.md).
 * The last band is whatever is longer. */
#define RUNS 6
static const uint16_t RUN_LEN[RUNS - 1] = {1, 3, 15, 63, 255};

enum { R_WIFI, R_BT, R_N };
typedef struct {
    bool on;
    int64_t since;   /* when it was last switched on */
    int64_t on_us;   /* the time it was on, closed spells only */
    uint32_t ons;
    uint32_t gap[BANDS], len[BANDS];
    uint32_t run;                  /* the run under way */
    uint32_t runs[RUNS], run_max;  /* the runs that ended, and the longest */
    uint32_t in_runs;              /* wake-ups in runs: what the latency did not save */
} radio_t;

/* Under s_mux: the radios switch from their own tasks. */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static radio_t s_radio[R_N];
static uint32_t s_hci_cmd, s_hci_acl, s_ctl_evt, s_ctl_acl, s_i2c;

static int band(const uint16_t *edge_ms, int64_t us)
{
    int b = 0;
    while (b < BANDS - 1 && us >= (int64_t)edge_ms[b] * 1000) {
        b++;
    }
    return b;
}

static void mark(esp_phy_modem_t modem, bool on)
{
    const int i = modem == PHY_MODEM_WIFI ? R_WIFI : modem == PHY_MODEM_BT ? R_BT : -1;
    if (i < 0) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL_SAFE(&s_mux);
    radio_t *r = &s_radio[i];
    if (on && !r->on) {
        if (r->ons > 0) {
            r->gap[band(GAP_MS, now - r->since)]++;
            /* One connection interval after the last, give or take half: the
             * very next event. With no link (advertising), 20 ms. */
            const uint32_t itvl = ble_kbd_conn_interval();
            const int64_t next  = itvl != 0 ? (int64_t)itvl * 1250 * 3 / 2 : 20000;
            if (i == R_BT && now - r->since < next) {
                r->run++;
                r->in_runs++;
            } else if (r->run > 0) {
                int b = 0;
                while (b < RUNS - 1 && r->run > RUN_LEN[b]) {
                    b++;
                }
                r->runs[b]++;
                if (r->run > r->run_max) {
                    r->run_max = r->run;
                }
                r->run = 0;
            }
        }
        r->since = now;
        r->ons++;
    } else if (!on && r->on) {
        r->on_us += now - r->since;
        r->len[band(ON_MS, now - r->since)]++;
    }
    r->on = on;
    portEXIT_CRITICAL_SAFE(&s_mux);
}

void __wrap_esp_phy_enable(esp_phy_modem_t modem)
{
    mark(modem, true);
    __real_esp_phy_enable(modem);
}

void __wrap_esp_phy_disable(esp_phy_modem_t modem)
{
    __real_esp_phy_disable(modem);
    mark(modem, false);
}

/* What the Bluetooth host hands the controller: an HCI command (1) or data
 * for the link (2). Either wakes a sleeping controller. */
void __wrap_esp_vhci_host_send_packet(uint8_t *data, uint16_t len)
{
    if (len > 0) {
        portENTER_CRITICAL_SAFE(&s_mux);
        if (data[0] == 1) {
            s_hci_cmd++;
        } else {
            s_hci_acl++;
        }
        portEXIT_CRITICAL_SAFE(&s_mux);
    }
    __real_esp_vhci_host_send_packet(data, len);
}

/* And what the controller hands the host: an event, or data the computer
 * sent over the link (a read of an attribute, the Caps Lock LED). */
int __wrap_ble_transport_to_hs_evt_impl(void *buf)
{
    __atomic_fetch_add(&s_ctl_evt, 1, __ATOMIC_RELAXED);
    return __real_ble_transport_to_hs_evt_impl(buf);
}

int __wrap_ble_transport_to_hs_acl_impl(struct os_mbuf *om)
{
    __atomic_fetch_add(&s_ctl_acl, 1, __ATOMIC_RELAXED);
    return __real_ble_transport_to_hs_acl_impl(om);
}

esp_err_t __wrap_i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t *w, size_t n, int ms)
{
    __atomic_fetch_add(&s_i2c, 1, __ATOMIC_RELAXED);
    return __real_i2c_master_transmit(d, w, n, ms);
}

esp_err_t __wrap_i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t *w, size_t wn, uint8_t *r,
                                             size_t rn, int ms)
{
    __atomic_fetch_add(&s_i2c, 1, __ATOMIC_RELAXED);
    return __real_i2c_master_transmit_receive(d, w, wn, r, rn, ms);
}

/* lwIP's connections, counted on its own task: the lists are its alone. */
typedef struct {
    int active, time_wait, listening;
} tcp_count_t;

static esp_err_t tcp_count(void *ctx)
{
    tcp_count_t *c = ctx;
    for (const struct tcp_pcb *p = tcp_active_pcbs; p != NULL; p = p->next) {
        c->active++;
    }
    for (const struct tcp_pcb *p = tcp_tw_pcbs; p != NULL; p = p->next) {
        c->time_wait++;
    }
    for (const struct tcp_pcb_listen *p = tcp_listen_pcbs.listen_pcbs; p != NULL; p = p->next) {
        c->listening++;
    }
    return ESP_OK;
}

static void print_bands(const char *what, const uint16_t *edge_ms, const uint32_t *now, const uint32_t *then)
{
    printf("radio:   %s", what);
    for (int b = 0; b < BANDS; b++) {
        if (b < BANDS - 1) {
            printf(" <%u ms: %" PRIu32 ",", edge_ms[b], now[b] - then[b]);
        } else {
            printf(" longer: %" PRIu32 "\n", now[b] - then[b]);
        }
    }
}

void radio_probe_command(const char *a)
{
    static radio_t then[R_N];
    static uint32_t cmd0, acl0, evt0, in0, i2c0;
    static uint8_t map0[5];
    static int64_t at0;
    while (*a == ' ') {
        a++;
    }
    const bool quiet = !strncmp(a, "quiet", 5);
    if (quiet || !strncmp(a, "ps", 2)) {
        const char *v = a + (quiet ? 5 : 2);
        while (*v == ' ') {
            v++;
        }
        if (*v != '0' && *v != '1') {
            printf("radio: %s 0|1\n", quiet ? "quiet" : "ps");
            return;
        }
        if (quiet) {
            net_wifi_ps_as_quiet(*v == '1');
            printf("radio: Wi-Fi's power saving %s, until the next restart\n",
                   *v == '1' ? "as in the quiet from now on, with the chip awake" : "follows the quiet again");
            return;
        }
        net_wifi_ps_listen(*v == '1');
        printf("radio: while quiet Wi-Fi listens to %s, until the next restart\n",
               *v == '1' ? "one beacon in as many as the access point was told" : "every beacon, as when not quiet");
        return;
    }
    if (!strncmp(a, "listen", 6)) {
        char *end;
        const long n = strtol(a + 6, &end, 10);
        if (end == a + 6 || n < 0 || n > 16) {
            printf("radio: listen 0..16\n");
            return;
        }
        const esp_err_t err = net_wifi_listen_set((unsigned)n);
        printf("radio: a listen interval of %ld beacons, until the next restart, said while Battery saver is on (`sleep"
               " saver 1`): %s\n",
               n, err == ESP_OK ? "leaving the network to rejoin with it" : esp_err_to_name(err));
        return;
    }
    if (!strncmp(a, "drop", 4)) {
        const esp_err_t err = net_wifi_listen_drop();
        printf("radio: %s\n", err == ESP_OK                  ? "leaving the network, counted as a link lost while quiet"
                              : err == ESP_ERR_INVALID_STATE ? "no link to drop"
                                                             : esp_err_to_name(err));
        return;
    }

    radio_t r[R_N];
    portENTER_CRITICAL(&s_mux);
    const int64_t now = esp_timer_get_time();
    memcpy(r, s_radio, sizeof(r));
    const uint32_t cmd = s_hci_cmd, acl = s_hci_acl;
    portEXIT_CRITICAL(&s_mux);
    const uint32_t i2c = s_i2c, evt = s_ctl_evt, in = s_ctl_acl;
    const double secs   = (now - at0) / 1e6;
    static const char *const name[R_N] = {"Wi-Fi", "Bluetooth"};
    printf("radio: in %.1f s\n", secs);
    for (int i = 0; i < R_N; i++) {
        /* A spell that is still open counts up to now, on both sides. */
        const int64_t on_now  = r[i].on_us + (r[i].on ? now - r[i].since : 0);
        const int64_t on_then = then[i].on_us + (then[i].on ? at0 - then[i].since : 0);
        printf("radio: %s switched the radio on %" PRIu32 " times (%.2f/s) and held it %.2f %% of the time\n", name[i],
               r[i].ons - then[i].ons, secs > 0 ? (r[i].ons - then[i].ons) / secs : 0.0,
               secs > 0 ? (on_now - on_then) / 1e4 / secs : 0.0);
        print_bands("after the one before:", GAP_MS, r[i].gap, then[i].gap);
        print_bands("on for:", ON_MS, r[i].len, then[i].len);
    }
    /* Runs that ended since the last `radio`; the longest is since the start. */
    const radio_t *bt = &r[R_BT], *bt0 = &then[R_BT];
    printf("radio:   %" PRIu32 " of Bluetooth's wake-ups came at the very next connection event, in runs of 1: %" PRIu32
           ", 2-3: %" PRIu32 ", 4-15: %" PRIu32 ", 16-63: %" PRIu32 ", 64-255: %" PRIu32 ", longer: %" PRIu32
           "; the longest since the start %" PRIu32 "\n",
           bt->in_runs - bt0->in_runs, bt->runs[0] - bt0->runs[0], bt->runs[1] - bt0->runs[1],
           bt->runs[2] - bt0->runs[2], bt->runs[3] - bt0->runs[3], bt->runs[4] - bt0->runs[4],
           bt->runs[5] - bt0->runs[5], bt->run_max);

    ble_kbd_probe_t b;
    ble_kbd_probe(&b);
    if (b.connected) {
        const unsigned itvl = b.itvl * 125u; /* 1.25 ms units, in 0.01 ms */
        const double every  = b.itvl * 1.25e-3;
        printf("radio: Bluetooth link: interval %u.%02u ms, latency %u, timeout %u ms: %.2f events/s with every skip"
               " taken, %.1f with none\n",
               itvl / 100, itvl % 100, b.latency, b.timeout * 10u, 1 / (every * (b.latency + 1)), 1 / every);
        if (b.map_ok) {
            printf("radio: Bluetooth channel map %02x%02x%02x%02x%02x, %s the last `radio`'s (this look is one command"
                   " to the controller)\n",
                   b.map[4], b.map[3], b.map[2], b.map[1], b.map[0], memcmp(b.map, map0, 5) ? "NOT" : "the same as");
            memcpy(map0, b.map, 5);
        }
    } else {
        printf("radio: Bluetooth link: none\n");
    }
    printf("radio: Bluetooth controller: %s; held awake for keys %" PRIu32 " times, let go %" PRIu32
           " times; the host handed it %" PRIu32 " commands and %" PRIu32 " data packets, and got %" PRIu32
           " events and %" PRIu32 " data packets from it\n",
           b.held ? "HELD AWAKE for keys" : b.asleep ? "asleep now" : "awake now, free to sleep", b.holds, b.releases,
           cmd - cmd0, acl - acl0, evt - evt0, in - in0);

    net_wifi_probe_t w;
    net_wifi_probe(&w);
    static const char *const ps_name[] = {"none, awake (NONE)", "every DTIM beacon (MIN_MODEM)",
                                          "the listen interval (MAX_MODEM)"};
    printf("radio: Wi-Fi power saving now: %s, coexistence power management %s; asked for: upload %d, quiet %d,"
           " somebody at the settings page %d; the access point was told %u beacons, the quiet listens to one in"
           " %u (0: every one)\n",
           w.ps >= 0 && w.ps < 3 ? ps_name[w.ps] : "not read", w.coex ? "on" : "off", w.upload, w.quiet, w.page,
           w.listen_assoc, w.every || w.listen_want < 2 ? 0 : w.listen_assoc);
    printf("radio: listen interval wanted: %u beacons, Battery saver %s; on this network %s (attempts failed in a row"
           " %u, losses while quiet %u)\n",
           w.listen_want, w.saver ? "on" : "off: 3 is said",
           w.gave_up ? "GIVEN UP, 3 from here on" : w.trying ? "trying 3 at the next attempt" : "not given up", w.fails,
           w.drops);

    tcp_count_t t = {0};
    if (esp_netif_tcpip_exec(tcp_count, &t) == ESP_OK) {
        printf("radio: TCP connections: %d active, %d in TIME_WAIT (either keeps lwIP's 250 ms timer running), %d"
               " listening\n",
               t.active, t.time_wait, t.listening);
    }
    printf("radio: %.1f I2C transfers/s\n", secs > 0 ? (i2c - i2c0) / secs : 0.0);

    memcpy(then, r, sizeof(then));
    cmd0 = cmd, acl0 = acl, evt0 = evt, in0 = in, i2c0 = i2c, at0 = now;
}

#endif /* RADIO_PROBE */
