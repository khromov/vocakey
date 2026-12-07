/* The board's wiring outside the display: the shared I2C bus, and the ES8311
 * audio path (Waveshare ESP32-S3-Touch-AMOLED-1.8 V2).
 *
 * Halo owns the panel, the touch controller and the TCA9554 IO expander, and
 * it creates the one I2C bus they all hang off. Everything else on that bus
 * -- the AXP2101 (pmic.c), the QMI8658 (orient.c), the ES8311's control port
 * (here) -- adds its own device to Halo's bus through board_i2c_bus(). The
 * i2c_master driver serialises transactions between devices, so nobody has to
 * coordinate with Halo beyond not touching its chips. */
#pragma once

#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_codec_dev.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The bus Halo creates in ui_init(). */
#define BOARD_I2C_PORT I2C_NUM_0
#define BOARD_I2C_SDA  15
#define BOARD_I2C_SCL  14

/* One rate for both directions: the duplex pair shares its clocks, so the
 * speaker plays at the microphone's rate. A tone rendered at any other rate
 * plays back at the wrong pitch. audio_capture.h's AUDIO_SAMPLE_RATE must
 * match; audio_capture.c checks that at compile time. */
#define BOARD_AUDIO_SAMPLE_RATE 16000

/* Samples in one I2S DMA buffer, both directions: 5 ms. Small, because a
 * tone written to the speaker waits for the buffer being played before it
 * starts, and because each microphone read is timed to its buffer (below). */
#define BOARD_AUDIO_DMA_FRAMES 80
#define BOARD_AUDIO_DMA_US (BOARD_AUDIO_DMA_FRAMES * 1000000LL / BOARD_AUDIO_SAMPLE_RATE)

/* The shared I2C bus. Fails with ESP_ERR_INVALID_STATE (and says why in the
 * log) until ui_init() has created it; *out is then NULL. */
esp_err_t board_i2c_bus(i2c_master_bus_handle_t *out);

/* Creates that bus here. Only for a start on which the display engine refused
 * to come up (ui_init() failed) and so did not create it: the PMIC, the codec
 * and the accelerometer are still needed for the device to work without its
 * screen. Calling it when the bus exists is harmless. */
esp_err_t board_i2c_create(void);

/* I2S_NUM_1 as one duplex channel pair (16 kHz, 16-bit, mono, Philips) and the
 * codec data interface over it. Idempotent: later calls return ESP_OK without
 * touching the running channels. Called by the two getters below, so calling
 * it directly is only needed to get an error code. */
esp_err_t board_audio_init(void);

/* The ES8311 as a microphone and as a speaker: two esp_codec_dev handles on
 * the one chip, each with its own codec instance, sharing the I2S pair. The
 * first call creates the handle (bringing up I2S if needed and adding the
 * codec's control port to the I2C bus); later calls return the same one. NULL
 * on failure, with the reason in the log. The caller opens it with
 * esp_codec_dev_open() and sets gain or volume.
 *
 * Call from one task at bring-up: creation is not guarded against two tasks
 * racing to it. Open the microphone before the speaker; see beeper.h. */
esp_codec_dev_handle_t board_codec_microphone(void);
esp_codec_dev_handle_t board_codec_speaker(void);

/* Reads one DMA buffer, BOARD_AUDIO_DMA_FRAMES samples, from the opened
 * microphone, and says when the last of them was taken: when the I2S driver
 * finished that buffer, on the esp_timer clock. That is what lets the
 * recorder keep the device's own tones out of a clip (core/tonegate.h). The
 * codec's filters delay the sound by a little more; the tone margin in
 * beeper.c covers it. Returns ESP_CODEC_DEV_OK (0) or the codec's error. Only
 * the capture task calls it. */
int board_mic_read(int16_t *pcm, int64_t *last_us);

#ifdef __cplusplus
}
#endif
