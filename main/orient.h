/* Which way up the screen is: upright, flipped 180 degrees, or picked between
 * those two by the QMI8658 accelerometer.
 *
 * The only display call is ui_set_flip(), which turns the picture and the
 * touch screen together, so nothing else has to know. */
#pragma once

#include "config_store.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Applies `mode` and starts the task that applies later settings and, in
 * ORIENT_AUTO, follows the accelerometer. The task looks for the sensor on the
 * shared I2C bus as it starts, and keeps it switched off in the other modes.
 * Call once, after ui_init() (the bus), pmic_init() and config_load().
 * Without an accelerometer, ORIENT_AUTO shows upright. */
esp_err_t orient_start(orient_t mode);

/* A new setting, from the settings page or the device. Safe from any task.
 * A legacy landscape value is taken as its portrait counterpart. */
void orient_set_mode(orient_t mode);

/* The board is quiet (sleep_gate.h), or no longer: in Automatic the
 * accelerometer is then read once a second instead of five times. From any
 * task. */
void orient_quiet(bool quiet);

#ifdef __cplusplus
}
#endif
