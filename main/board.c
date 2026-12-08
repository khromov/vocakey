#include "board.h"

#include <stdbool.h>

#include "core/tonegate.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "board";

/* I2S to the ES8311, per the board schematic and Waveshare's reference code. */
#define I2S_PORT  I2S_NUM_1
#define I2S_MCLK  16
#define I2S_BCLK  9
#define I2S_WS    45
#define I2S_DOUT  8  /* ESP32 -> codec DAC -> speaker */
#define I2S_DIN   10 /* microphone -> codec ADC -> ESP32 */

/* The NS4150B speaker amplifier's enable line, active high. The codec driver
 * switches it with the DAC, and board_audio_sleep() puts it back up behind
 * the driver; nothing else may drive this pin. */
#define PA_ENABLE_GPIO 46

/* From its enable going high until the amplifier passes sound. Measured on
 * the board with the microphone: a tone that would sound 110-148 ms after the
 * enable is not heard at all, one at 140-178 ms is heard from 160 ms on, one
 * from 160 ms is whole. With a margin. */
#define AMP_START_US 180000

/* The amplifier runs from 5 V and the codec's DAC from 3.3 V. esp_codec_dev
 * turns these into a fixed hardware gain (20*log10(3.3/5) = -3.6 dB) that it
 * offsets every output volume by; the beeper's volume was tuned with them. */
#define PA_VOLTAGE  5.0f
#define DAC_VOLTAGE 3.3f

static i2s_chan_handle_t s_tx, s_rx;
static bool s_tx_on, s_rx_on;
static const audio_codec_data_if_t *s_data_if;
static esp_codec_dev_handle_t s_mic, s_spk;
/* The codec driver's own instance behind each handle: board_audio_sleep()
 * and board_audio_wake() switch the chip through them. */
static const audio_codec_if_t *s_mic_if, *s_spk_if;
static bool s_asleep;         /* between board_audio_sleep() and board_audio_wake() */
static int64_t s_amp_ready_us; /* the amplifier passes sound from here on (board_amp_ready_us()) */

/* 18 buffers of 5 ms: the same 90 ms the driver's default of 6 x 15 ms gave
 * the microphone to ride out a stalled reader, in the same internal RAM. */
#define DMA_BUFFERS 18

/* When the microphone's buffers finished, for board_mic_read(). Written by
 * the driver's callback, read by the capture task (on either core), so under
 * a lock. RX_TIMES covers more buffers than the driver can hold unread. */
#define RX_TIMES 32
static portMUX_TYPE s_rx_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_rx_done;    /* buffers finished since the channel was made */
static uint32_t s_rx_dropped; /* of those, thrown away unread */
static int64_t s_rx_done_at[RX_TIMES];
static miclock_t s_miclock;
static int64_t s_rx_started_us; /* when board_audio_wake() last started the channel; 0: running since boot */

static bool on_rx_done(i2s_chan_handle_t chan, i2s_event_data_t *event, void *ctx)
{
    (void)chan, (void)event, (void)ctx;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL_ISR(&s_rx_lock);
    s_rx_done_at[s_rx_done % RX_TIMES] = now;
    s_rx_done++;
    portEXIT_CRITICAL_ISR(&s_rx_lock);
    return false;
}

static bool on_rx_dropped(i2s_chan_handle_t chan, i2s_event_data_t *event, void *ctx)
{
    (void)chan, (void)event, (void)ctx;
    portENTER_CRITICAL_ISR(&s_rx_lock);
    s_rx_dropped++;
    portEXIT_CRITICAL_ISR(&s_rx_lock);
    return false;
}

esp_err_t board_i2c_bus(i2c_master_bus_handle_t *out)
{
    ESP_RETURN_ON_FALSE(out != NULL, ESP_ERR_INVALID_ARG, TAG, "out is NULL");
    *out = NULL;
    i2c_master_bus_handle_t bus = NULL;
    const esp_err_t err = i2c_master_get_bus_handle(BOARD_I2C_PORT, &bus);
    if (err != ESP_OK || bus == NULL) {
        ESP_LOGE(TAG, "I2C bus %d does not exist yet (%s): ui_init() creates it and must run first",
                 (int)BOARD_I2C_PORT, esp_err_to_name(err));
        return ESP_ERR_INVALID_STATE;
    }
    *out = bus;
    return ESP_OK;
}

esp_err_t board_i2c_create(void)
{
    i2c_master_bus_handle_t bus = NULL;
    if (i2c_master_get_bus_handle(BOARD_I2C_PORT, &bus) == ESP_OK && bus != NULL) {
        return ESP_OK;
    }
    /* The same bus the display engine makes: internal pull-ups on, a short
     * glitch filter, each device added at its own speed. */
    const i2c_master_bus_config_t cfg = {
        .i2c_port          = BOARD_I2C_PORT,
        .sda_io_num        = BOARD_I2C_SDA,
        .scl_io_num        = BOARD_I2C_SCL,
        .clk_source        = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&cfg, &bus), TAG, "create I2C bus");
    ESP_LOGW(TAG, "I2C bus %d created here: the display engine did not start", (int)BOARD_I2C_PORT);
    return ESP_OK;
}

static void i2s_teardown(void)
{
    /* i2s_del_channel() refuses a channel that is still enabled. */
    if (s_tx_on) {
        (void)i2s_channel_disable(s_tx);
        s_tx_on = false;
    }
    if (s_rx_on) {
        (void)i2s_channel_disable(s_rx);
        s_rx_on = false;
    }
    if (s_tx != NULL) {
        (void)i2s_del_channel(s_tx);
        s_tx = NULL;
    }
    if (s_rx != NULL) {
        (void)i2s_del_channel(s_rx);
        s_rx = NULL;
    }
}

esp_err_t board_audio_init(void)
{
    if (s_data_if != NULL) {
        return ESP_OK;
    }

    /* One controller, both directions: the ES8311 is a single I2S slave with
     * a DAC on DOUT and an ADC on DIN, clocked by our MCLK/BCLK/WS. */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_PORT, I2S_ROLE_MASTER);
    /* Send zeros when the writer falls behind, so a stalled beep goes quiet
     * instead of looping the last DMA buffer through the speaker. */
    chan_cfg.auto_clear = true;
    chan_cfg.dma_frame_num = BOARD_AUDIO_DMA_FRAMES;
    chan_cfg.dma_desc_num  = DMA_BUFFERS;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, &s_rx), TAG, "I2S%d channels",
                        (int)I2S_PORT);

    const i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg =
            {
                .mclk = I2S_MCLK,
                .bclk = I2S_BCLK,
                .ws   = I2S_WS,
                .dout = I2S_DOUT,
                .din  = I2S_DIN,
                .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
            },
    };

    esp_err_t err = i2s_channel_init_std_mode(s_tx, &std_cfg);
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_tx);
        s_tx_on = err == ESP_OK;
    }
    if (err == ESP_OK) {
        err = i2s_channel_init_std_mode(s_rx, &std_cfg);
    }
    if (err == ESP_OK) {
        /* Before enabling: the driver takes callbacks only on a stopped channel. */
        const i2s_event_callbacks_t cbs = {.on_recv = on_rx_done, .on_recv_q_ovf = on_rx_dropped};
        err = i2s_channel_register_event_callback(s_rx, &cbs, NULL);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_rx);
        s_rx_on = err == ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S%d at %d Hz: %s", (int)I2S_PORT, BOARD_AUDIO_SAMPLE_RATE,
                 esp_err_to_name(err));
        i2s_teardown();
        return err;
    }

    audio_codec_i2s_cfg_t i2s_cfg = {
        .port      = I2S_PORT,
        .rx_handle = s_rx,
        .tx_handle = s_tx,
    };
    s_data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (s_data_if == NULL) {
        ESP_LOGE(TAG, "codec data interface");
        i2s_teardown();
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "I2S%d up: %d Hz, 16-bit, mono, duplex", (int)I2S_PORT, BOARD_AUDIO_SAMPLE_RATE);
    return ESP_OK;
}

/* One ES8311 codec instance with its own control port and GPIO interface, the
 * way Waveshare's reference code builds each of the two handles: the chip is
 * the I2S slave (master_mode false), clocked from our MCLK (use_mclk), with an
 * analog microphone. */
static esp_codec_dev_handle_t new_es8311(const char *what, esp_codec_dec_work_mode_t mode,
                                         esp_codec_dev_type_t dev_type, const audio_codec_if_t **codec)
{
    if (board_audio_init() != ESP_OK) {
        return NULL;
    }
    i2c_master_bus_handle_t bus;
    if (board_i2c_bus(&bus) != ESP_OK) {
        return NULL;
    }

    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port       = BOARD_I2C_PORT,
        .addr       = ES8311_CODEC_DEFAULT_ADDR, /* 0x30: the 8-bit form of 0x18 */
        .bus_handle = bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);

    const audio_codec_if_t *codec_if = NULL;
    if (gpio_if != NULL && ctrl_if != NULL) {
        es8311_codec_cfg_t cfg = {
            .ctrl_if     = ctrl_if,
            .gpio_if     = gpio_if,
            .codec_mode  = mode,
            .pa_pin      = PA_ENABLE_GPIO,
            .pa_reverted = false,
            .master_mode = false,
            .use_mclk    = true,
            .digital_mic = false,
            .invert_mclk = false,
            .invert_sclk = false,
            .hw_gain     = {.pa_voltage = PA_VOLTAGE, .codec_dac_voltage = DAC_VOLTAGE},
        };
        /* Talks to the chip: an I2C failure here is a missing or unpowered
         * codec, not a configuration problem. */
        codec_if = es8311_codec_new(&cfg);
    }

    esp_codec_dev_handle_t dev = NULL;
    if (codec_if != NULL) {
        esp_codec_dev_cfg_t dev_cfg = {
            .dev_type = dev_type,
            .codec_if = codec_if,
            .data_if  = s_data_if,
        };
        dev = esp_codec_dev_new(&dev_cfg);
    }

    if (dev == NULL) {
        ESP_LOGE(TAG, "ES8311 %s: %s", what,
                 gpio_if == NULL || ctrl_if == NULL ? "out of memory"
                 : codec_if == NULL                 ? "codec did not answer on I2C"
                                                    : "codec device");
        if (codec_if != NULL) {
            audio_codec_delete_codec_if(codec_if);
        }
        if (ctrl_if != NULL) {
            audio_codec_delete_ctrl_if(ctrl_if);
        }
        if (gpio_if != NULL) {
            audio_codec_delete_gpio_if(gpio_if);
        }
        codec_if = NULL;
    }
    *codec = codec_if;
    return dev;
}

esp_codec_dev_handle_t board_codec_microphone(void)
{
    if (s_mic == NULL) {
        /* The chip in both directions, exposed as an input device. */
        s_mic = new_es8311("microphone", ESP_CODEC_DEV_WORK_MODE_BOTH, ESP_CODEC_DEV_TYPE_IN, &s_mic_if);
    }
    return s_mic;
}

esp_codec_dev_handle_t board_codec_speaker(void)
{
    if (s_spk == NULL) {
        /* The DAC only, but registered as an IN_OUT device, as Waveshare's
         * reference code does; this is the configuration the board is known
         * to work in alongside the microphone. */
        s_spk = new_es8311("speaker", ESP_CODEC_DEV_WORK_MODE_DAC, ESP_CODEC_DEV_TYPE_IN_OUT, &s_spk_if);
    }
    return s_spk;
}

esp_err_t board_audio_sleep(void)
{
    if (s_asleep) {
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(s_mic_if != NULL && s_tx_on && s_rx_on, ESP_ERR_INVALID_STATE, TAG,
                        "the audio path is not up");
    /* The chip, by its driver: each half is disabled as closing its handle
     * would (the speaker's is muted and the amplifier's enable taken low),
     * and with the second of the two the driver powers the chip down. The
     * handles stay open, so that waking is the driver's own start and no
     * more. A write that fails leaves a half the next wake sets up again. */
    int err = ESP_CODEC_DEV_OK;
    if (s_spk_if != NULL) {
        err |= s_spk_if->enable(s_spk_if, false);
    }
    err |= s_mic_if->enable(s_mic_if, false);
    if (err != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "the codec did not take its standby (%d)", err);
    }
    /* Then its clocks. The channels directly: through the handles the driver
     * would set I2S up again on the way back (25 ms a handle, measured). */
    (void)i2s_channel_disable(s_rx);
    (void)i2s_channel_disable(s_tx);
    s_rx_on = s_tx_on = false;
#if !CONFIG_VOCAKEY_DARK_AMP_OFF
    /* The amplifier back on, behind the driver. Off, the first tone after a
     * wake could not sound for AMP_START_US: a press out of the dark would get
     * its tone, and its recording its start, that much later. It went down
     * with the DAC, which hides whatever the DAC's power-down puts on its
     * output, and it starts again now, with nothing to play. */
    (void)gpio_set_level(PA_ENABLE_GPIO, 1);
    s_amp_ready_us = esp_timer_get_time() + AMP_START_US;
#endif
    s_asleep = true;
    return ESP_OK;
}

esp_err_t board_audio_wake(void)
{
    if (!s_asleep) {
        return ESP_OK;
    }
    /* I2S first: the codec's state machine runs from MCLK.
     *
     * A started TX channel plays its 18 DMA buffers round and round, and
     * hands a writer the buffers it has finished, oldest first. Running, the
     * oldest is the next to play, so a tone starts within 5 ms. Just started,
     * the only finished buffer is the one that played last, which comes round
     * again 90 ms later: measured, a tone written right after the start
     * sounded 88 ms late, which is also 88 ms after the tone gate thinks it
     * did. Loading one sample of silence before the start puts the driver's
     * queue in order from the first buffer on (i2s_channel_preload_data()),
     * and a tone written at once then starts as it always does. */
    esp_err_t err = ESP_OK;
    if (!s_tx_on) {
        static const int16_t silence[1];
        size_t loaded = 0;
        err = i2s_channel_preload_data(s_tx, silence, sizeof(silence), &loaded);
        if (err == ESP_OK) {
            err = i2s_channel_enable(s_tx);
        }
        s_tx_on = err == ESP_OK;
    }
    if (err == ESP_OK && !s_rx_on) {
        err = i2s_channel_enable(s_rx);
        s_rx_on = err == ESP_OK;
        /* Starting the channel emptied its queue, and the reader stopped
         * before it did: the microphone's clock starts anew
         * (core/tonegate.h). */
        portENTER_CRITICAL(&s_rx_lock);
        s_miclock       = (miclock_t){0};
        s_rx_started_us = esp_timer_get_time();
        portEXIT_CRITICAL(&s_rx_lock);
    }
    ESP_RETURN_ON_ERROR(err, TAG, "I2S%d did not start again", (int)I2S_PORT);

    /* The chip, microphone first as at boot: the driver's start powers the
     * analog side, the ADC and the DAC up again, and raises the amplifier's
     * enable, which is up already. */
    int cerr = s_mic_if->enable(s_mic_if, true);
    if (cerr == ESP_CODEC_DEV_OK && s_spk_if != NULL) {
        cerr = s_spk_if->enable(s_spk_if, true);
    }
    /* Its standby set the DAC's volume register to nothing; the handle knows
     * what it was. The microphone's gain is the recorder's to pin again. */
    int volume = 0;
    if (cerr == ESP_CODEC_DEV_OK && s_spk != NULL && esp_codec_dev_get_out_vol(s_spk, &volume) == ESP_CODEC_DEV_OK) {
        cerr = esp_codec_dev_set_out_vol(s_spk, volume);
    }
    if (cerr != ESP_CODEC_DEV_OK) {
        /* Clocked, but not known to be set up: asleep still, for the next try. */
        ESP_LOGE(TAG, "the codec did not start again (%d)", cerr);
        return ESP_FAIL;
    }
#if CONFIG_VOCAKEY_DARK_AMP_OFF
    /* The amplifier slept too, and the driver's start has just enabled it. */
    s_amp_ready_us = esp_timer_get_time() + AMP_START_US;
#endif
    s_asleep = false;
    return ESP_OK;
}

int64_t board_amp_ready_us(void) { return s_amp_ready_us; }

int64_t board_mic_started_us(void)
{
    portENTER_CRITICAL(&s_rx_lock);
    const int64_t at = s_rx_started_us;
    portEXIT_CRITICAL(&s_rx_lock);
    return at;
}

int board_mic_read(int16_t *pcm, int64_t *last_us)
{
    if (s_mic == NULL) {
        return ESP_CODEC_DEV_WRONG_STATE;
    }
    portENTER_CRITICAL(&s_rx_lock);
    const uint32_t before = s_rx_done;
    portEXIT_CRITICAL(&s_rx_lock);

    const int64_t t0 = esp_timer_get_time();
    const int err    = esp_codec_dev_read(s_mic, pcm, BOARD_AUDIO_DMA_FRAMES * sizeof(int16_t));
    const int64_t t1 = esp_timer_get_time();
    if (err != ESP_CODEC_DEV_OK) {
        return err;
    }

    /* A read that found a buffer waiting returns in microseconds; one that
     * had to wait for the next took most of a buffer's 5 ms. */
    const bool waited = t1 - t0 >= BOARD_AUDIO_DMA_US / 2;
    int64_t at        = t1;
    portENTER_CRITICAL(&s_rx_lock);
    const uint32_t after = s_rx_done;
    if (after != 0) {
        const uint32_t idx = miclock_next(&s_miclock, before, after, s_rx_dropped, waited);
        const uint32_t age = after - 1 - idx;
        at = age < RX_TIMES ? s_rx_done_at[idx % RX_TIMES]
                            : s_rx_done_at[(after - 1) % RX_TIMES] - (int64_t)age * BOARD_AUDIO_DMA_US;
    }
    portEXIT_CRITICAL(&s_rx_lock);
    *last_us = at;
    return ESP_CODEC_DEV_OK;
}
