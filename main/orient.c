#include "orient.h"

#include <math.h>
#include <stdbool.h>

#include "board.h"
#include "core/quietgrid.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
/* qmi8658.h defines its own M_PI, which <math.h> already has. */
#undef M_PI
#include "qmi8658.h"
#include "sleep_gate.h"
#include "psram_task.h"
#include "ui.h"

static const char *TAG = "orient";

/* Auto-flip: gravity along the panel's long axis (the IMU's X) picks upright
 * or flipped. A reading counts only when it is unambiguous -- the board tilted
 * at least ~35 degrees from flat, X clearly ahead of Y -- and it must hold for
 * STABLE_SAMPLES in a row, so walking with it does not flip the screen. Lying
 * flat, or on its side (gravity along Y), keeps whatever was last chosen. */
#define POLL_MS         200
#define STABLE_SAMPLES  3
/* While the board is quiet (sleep_gate.h: the screen dark, the chip free to
 * sleep) the sensor is read once a second instead: nobody sees the picture
 * turn, and five reads a second are five wake-ups. A turn is then followed
 * after three seconds; the moment the quiet ends the task is back at POLL_MS,
 * so a board turned and woken at once shows its picture the old way up for
 * 0.6 s, as a lit one does. The second is on the quiet's grid (sleep_gate.h):
 * the read comes at a wake-up the dark screen's frame makes anyway. */
#define QUIET_POLL_MS   1000
#define MIN_TILT_MG     550.0f
#define MIN_LEAD_MG     250.0f
/* A sensor that answers but never samples reads exactly 0, 0, 0 -- which is
 * what it does until it is soft-reset at boot. Report that once, with its
 * registers, rather than silently never flipping. */
#define ZERO_REPORT_SAMPLES 25

/* The real soft reset, from Waveshare's own QMI8658 example. Not
 * qmi8658_reset(): that writes 0x80 to CTRL1, which selects 3-wire SPI rather
 * than resetting anything. The sensor stays powered across an ESP32 reset, so
 * without this it keeps whatever mode the last firmware left it in. */
#define QMI_REG_RESET     0x60
#define QMI_RESET_CMD     0xB0
#define QMI_RESET_WAIT_MS 30
#define QMI_CTRL1_AI      0x60 /* address auto-increment, as the component sets it */

/* The accelerometer runs only while the mode is Automatic. With both sensors
 * off (CTRL7 = 0, the datasheet's Power-On Default state) the QMI8658 keeps its
 * configuration and draws about 15 uA instead of 133 uA at 62.5 Hz, and
 * nothing polls it on the bus that touch and the PMIC share. Switched on, its
 * first good sample takes the Accel Turn On Time, 3 ms plus three samples
 * (QMI8658A datasheet, Table 7 and 7.3): 51 ms at 62.5 Hz. On the board the
 * samples at 19 and 36 ms read full scale (+-2000 mg), the one at 52 ms is
 * right. The task's first read comes a whole POLL_MS after it switches the
 * sensor on. */
#define ACCEL_TURN_ON_MS (3 + 3 * 16)
_Static_assert(POLL_MS >= ACCEL_TURN_ON_MS && QUIET_POLL_MS / 2 >= ACCEL_TURN_ON_MS,
               "the first read must wait out the turn-on time");
_Static_assert(QUIET_POLL_MS % QUIET_GRID_MS == 0, "on the quiet's grid");

/* Written by the orient task only, which finds the sensor as it starts. */
static qmi8658_dev_t s_imu;
static bool s_imu_ok;

/* The setting. Written by orient_set_mode() from any task; only the orient
 * task acts on it, so ui_set_flip() has one caller and a setting change can
 * never cross an auto-flip on its way to the screen. */
static volatile orient_t s_mode = ORIENT_UPRIGHT;
static TaskHandle_t volatile s_task;

static const char *mode_name(orient_t m)
{
    return m == ORIENT_FLIPPED ? "flipped" : m == ORIENT_AUTO ? "auto-flip" : "upright";
}

/* What the chip itself says: configuration, data-ready status, raw sample. */
static void dump_imu(const char *when)
{
    uint8_t ctrl[9] = {0}, status = 0, raw[6] = {0};
    (void)qmi8658_read_register(&s_imu, QMI8658_CTRL1, ctrl, sizeof(ctrl));
    (void)qmi8658_read_register(&s_imu, QMI8658_STATUS0, &status, 1);
    (void)qmi8658_read_register(&s_imu, QMI8658_AX_L, raw, sizeof(raw));
    ESP_LOGD(TAG, "QMI8658 %s: CTRL1..9 %02X %02X %02X %02X %02X %02X %02X %02X %02X "
                  "STATUS0 %02X raw %02X%02X %02X%02X %02X%02X",
             when, ctrl[0], ctrl[1], ctrl[2], ctrl[3], ctrl[4], ctrl[5], ctrl[6], ctrl[7], ctrl[8],
             status, raw[1], raw[0], raw[3], raw[2], raw[5], raw[4]);
}

/* Which way up a reading means, measured on a V2 board: held upright (the
 * panel's native portrait frame) the IMU reads +1 g on X, so -1 g on X is the
 * same hold turned 180 degrees. Gravity along Y means the board is on its
 * side, which is neither. */
static bool flip_from_gravity(float ax, float ay, bool *flipped)
{
    const float fx = fabsf(ax), fy = fabsf(ay);
    if (fx < MIN_TILT_MG) {
        return false; /* close to flat, or on its side: no opinion */
    }
    if (fx - fy < MIN_LEAD_MG) {
        return false; /* near a diagonal: no opinion */
    }
    *flipped = ax < 0;
    return true;
}

/* Finds the QMI8658 on Halo's bus, soft-resets it and configures it, the
 * accelerometer left off. On the orient task, so that app_main's boot path
 * does not wait for it (about 40 ms, the reset's 30 included). */
static void imu_init(void)
{
    i2c_master_bus_handle_t bus = NULL;
    if (board_i2c_bus(&bus) != ESP_OK) {
        bus = NULL; /* logged; fixed orientations still work */
    }
    const uint8_t addrs[] = {QMI8658_ADDRESS_HIGH, QMI8658_ADDRESS_LOW};
    for (size_t i = 0; bus != NULL && i < sizeof(addrs) && !s_imu_ok; i++) {
        if (i2c_master_probe(bus, addrs[i], 50) != ESP_OK) {
            continue;
        }
        if (qmi8658_init(&s_imu, bus, addrs[i]) != ESP_OK) {
            continue;
        }
        dump_imu("as found");
        /* Reset, then configure with the sensors off, and leave them off:
         * accel_power() switches the accelerometer on for Automatic. */
        (void)qmi8658_write_register(&s_imu, QMI_REG_RESET, QMI_RESET_CMD);
        vTaskDelay(pdMS_TO_TICKS(QMI_RESET_WAIT_MS));
        if (qmi8658_write_register(&s_imu, QMI8658_CTRL1, QMI_CTRL1_AI) == ESP_OK &&
            qmi8658_enable_sensors(&s_imu, QMI8658_DISABLE_ALL) == ESP_OK &&
            qmi8658_set_accel_range(&s_imu, QMI8658_ACCEL_RANGE_2G) == ESP_OK &&
            /* A normal-mode rate: the low-power rates (0x0C..0x0F) belong to
             * the chip's separate low-power mode, which nothing here enters. */
            qmi8658_set_accel_odr(&s_imu, QMI8658_ACCEL_ODR_62_5HZ) == ESP_OK) {
            qmi8658_set_accel_unit_mg(&s_imu, true);
            s_imu_ok = true;
            ESP_LOGI(TAG, "QMI8658 accelerometer at 0x%02X", addrs[i]);
            dump_imu("configured");
        }
    }
    if (!s_imu_ok) {
        ESP_LOGW(TAG, "QMI8658 not found; upright and flipped only");
    }
}

/* The accelerometer on or off (CTRL7); false if the sensor did not take it. */
static bool accel_power(bool on)
{
    if (qmi8658_enable_sensors(&s_imu, on ? QMI8658_ENABLE_ACCEL : QMI8658_DISABLE_ALL) != ESP_OK) {
        return false;
    }
    ESP_LOGD(TAG, "accelerometer %s", on ? "on" : "off");
    return true;
}

static volatile bool s_quiet; /* orient_quiet() */

static void orient_task(void *arg)
{
    (void)arg;
    /* Its own handle, before its first look at s_mode: a setting changed
     * from here on wakes it, and one changed before is seen by that look.
     * orient_start() writes it too, but only once the task exists, which can
     * be after it first ran (psram_task.h). */
    s_task = xTaskGetCurrentTaskHandle();
    imu_init();
    orient_t applied = ORIENT_COUNT; /* nothing on screen from us yet */
    bool shown = false, candidate = false;
    bool accel_on = false, accel_failed = false; /* as imu_init() left it */
    int stable = 0, zeros = 0;

    for (;;) {
        const orient_t mode = s_mode;
        if (mode != applied) {
            const bool first = applied == ORIENT_COUNT;
            applied = mode;
            if (mode == ORIENT_AUTO && !s_imu_ok) {
                ESP_LOGW(TAG, "no accelerometer; auto-flip shows upright");
            }
            /* Auto keeps what is on screen until the sensor has a settled
             * opinion -- except at start, when nothing is known yet. */
            if (mode != ORIENT_AUTO || !s_imu_ok || first) {
                shown = mode == ORIENT_FLIPPED;
                ui_set_flip(shown);
            }
            candidate = shown;
            stable = 0;
        }

        /* The sensor runs, and is polled, only in Automatic. A switch the
         * sensor did not take is tried again at the next poll, or at the next
         * setting change. */
        const bool polling = s_imu_ok && applied == ORIENT_AUTO;
        if (accel_on != polling) {
            const bool took = accel_power(polling);
            if (took) {
                accel_on = polling;
            } else if (!accel_failed) {
                ESP_LOGW(TAG, "accelerometer did not switch %s", polling ? "on" : "off");
            }
            accel_failed = !took;
        }

        /* A setting change wakes this at once; otherwise, in Automatic, it is
         * the sensor's poll. In any other mode, or without a sensor, there is
         * nothing to poll. */
        /* Quiet: the grid's next whole second that is half a second away or
         * more, so a sensor switched on just now has had its turn-on time. */
        const TickType_t poll =
            s_quiet ? quietgrid_wait_long(xTaskGetTickCount(), pdMS_TO_TICKS(QUIET_POLL_MS)) : pdMS_TO_TICKS(POLL_MS);
        const uint32_t woken = ulTaskNotifyTake(pdTRUE, !polling ? portMAX_DELAY : poll);
        if (woken != 0 || !polling || !accel_on) {
            continue;
        }

        float ax, ay, az;
        /* In mg (set in imu_init). Not qmi8658_read_accel_mg(): the
         * component declares it but never defines it. */
        if (qmi8658_read_accel(&s_imu, &ax, &ay, &az) != ESP_OK) {
            continue;
        }
        if (ax == 0 && ay == 0 && az == 0) {
            if (++zeros == ZERO_REPORT_SAMPLES) {
                ESP_LOGW(TAG, "accelerometer reads only zeros; auto-flip cannot work");
                dump_imu("reads zero");
            }
            continue;
        }
        zeros = 0;

        bool f;
        if (!flip_from_gravity(ax, ay, &f)) {
            stable = 0;
            continue;
        }
        if (f != candidate) {
            candidate = f;
            stable = 1;
            continue;
        }
        if (++stable >= STABLE_SAMPLES && candidate != shown) {
            shown = candidate;
            ESP_LOGI(TAG, "auto-flip: %s", shown ? "flipped" : "upright");
            ui_set_flip(shown);
        }
    }
}

void orient_set_mode(orient_t mode)
{
    mode = config_orient_from_int((int)mode);
    s_mode = mode;
    ESP_LOGI(TAG, "orientation: %s", mode_name(mode));

    /* Before orient_start() there is nothing to wake: it applies its own
     * argument. */
    TaskHandle_t task = s_task;
    if (task != NULL) {
        xTaskNotifyGive(task);
    }
}

void orient_quiet(bool quiet)
{
    s_quiet = quiet;
    TaskHandle_t task = s_task;
    if (task != NULL) {
        xTaskNotifyGive(task); /* its wait is of the old length */
    }
}

esp_err_t orient_start(orient_t mode)
{
    s_mode = config_orient_from_int((int)mode);
    ESP_LOGI(TAG, "orientation: %s", mode_name(s_mode));

    /* Core 1, away from the radio. Small: it reads six bytes five times a
     * second in Automatic, and waits for a setting change otherwise. It runs
     * without a sensor too, to apply setting changes. It finds the sensor
     * itself, on Halo's bus, which exists by now (ui_init() makes it, and the
     * PMIC is set up). Its stack is in PSRAM (psram_task.h): never start a
     * flash operation (NVS...) from this task. */
    if (task_create_psram_stack(orient_task, "orient", 3072, NULL, 3, (TaskHandle_t *)&s_task, 1) !=
        pdPASS) {
        s_task = NULL;
        ui_set_flip(s_mode == ORIENT_FLIPPED);
        ESP_LOGE(TAG, "task did not start; orientation is fixed until restart");
        return ESP_FAIL;
    }
    return ESP_OK;
}
