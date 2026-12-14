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

/* The pins in light sleep (sleep_gate.h). ESP-IDF gives every pin of the
 * ESP32-S3 a second configuration for the sleep, and sets it to "not
 * connected": no output, no input, no pull (its answer to a pin that floats
 * resetting the chip on a static discharge, CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND).
 * Right for a pin with nothing on it. On a wired one it would let go of the
 * line at every sleep, thirty times a second: the amplifier's enable (the
 * amplifier would switch off, and take 160 ms to pass sound again), the
 * panel's chip select and bus, the codec's clocks, the I2C lines' pull-ups,
 * and the inputs that wake the chip. So each wired pin keeps in the sleep
 * exactly what it has awake, and nothing on the board sees the chip sleep.
 * The lines the IO expander drives (the panel's reset and power, the touch
 * chip's reset) are its own outputs, and hold whatever the chip does.
 * Once, at start, after ui_init() (app_main.c says why); pins configured
 * later keep the setting, and whoever calls gpio_wakeup_disable() on one
 * (it undoes this) sets it again. */
void board_sleep_pins(void);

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

/* The whole audio path asleep, and back: for the dark screen. audio_capture.c
 * decides when, and keeps the capture task and the beeper off the path
 * meanwhile; nothing else calls these, and never two tasks at once.
 *
 * Asleep, both I2S channels are stopped (no clocks, no DMA interrupts) and
 * the ES8311 is in the standby its driver gives it when both of its halves
 * are closed: the ADC, the DAC, the microphone's amplifier and bias and the
 * references are powered down, and the chip keeps its registers. Its datasheet
 * gives 8 mA running and microamps in that standby. The two handles stay
 * open. ALDO1, the chip's analog rail and the microphone's supply, stays up:
 * with it cut for a minute, the microphone came back 700 counts off its level
 * 100 ms after the wake and 370 off at 120 ms, against 130 and 45 with it
 * left on (the capsule and its coupling settle again), for a rail that
 * carries next to nothing while the chip is in standby. The speaker's
 * amplifier sleeps too if `amp_off`, and is started again otherwise: it takes
 * 160 ms to start (board.c), and whoever wants a tone then has to wait for it
 * (board_amp_ready_us()). The caller decides (core/audiopath.h).
 *
 * board_audio_sleep() returns ESP_OK with the path asleep. If the chip did
 * not take all of its standby it is asleep all the same, its clocks stopped,
 * and the log says so. An error means the path is still up and untouched: the
 * chip's registers could not be read to be kept.
 *
 * board_audio_wake() takes about 5 ms, nearly all of it thirteen register
 * writes to the codec at 100 kHz, and returns ESP_OK with the path up: the
 * chip as it was before the sleep, register for register, and the amplifier
 * on. The speaker plays a tone written right behind it in full, if the
 * amplifier was on; if it slept too, the wake starts it first, and a tone has
 * to wait for board_amp_ready_us(). The microphone's first 20 ms are the
 * ADC coming up (clicks of a fifth of full scale), and its level then sits
 * about 1200 counts low and comes back over 130 ms: within 600 after 60 ms,
 * 120 after 100 ms, 40 after 120 ms. An error means the path is asleep still,
 * with nothing of it left running, and a later call starts again from the
 * beginning.
 *
 * Every transfer to the chip is tried three times before it counts as
 * failed. Both calls are harmless when there is nothing to do. */
esp_err_t board_audio_sleep(bool amp_off);
esp_err_t board_audio_wake(void);

/* While the path is asleep: the amplifier on (started again from the
 * beginning) or off, for a quiet that began or ended meanwhile. By the caller
 * of the two above, under the same rule; ESP_ERR_INVALID_STATE with the path
 * up, which always has it on. */
esp_err_t board_audio_amp(bool on);

/* Whether the amplifier's enable is high. Safe from any task. */
bool board_amp_on(void);

/* When the speaker's amplifier passes sound, on the esp_timer clock: in the
 * past, except for a moment after it was started again: by
 * board_audio_sleep() without `amp_off`, by board_audio_wake() if it slept
 * too, or by board_audio_amp(). A tone written before it would not be heard.
 * Safe from any task. */
int64_t board_amp_ready_us(void);

/* When board_audio_wake() last powered the ADC up, on the esp_timer clock; 0
 * if it has been up since boot. What it gives for a while after that is
 * itself coming up, not sound (audio_capture.h). Safe from any task. */
int64_t board_adc_on_us(void);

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
