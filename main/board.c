#include "board.h"

#include <stdbool.h>
#include <string.h>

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
 * raises it when it opens the DAC; after that only board_audio_sleep(),
 * board_audio_wake() and board_audio_amp() drive it, and nothing else may. */
#define PA_ENABLE_GPIO 46

/* From its enable going high until the amplifier passes sound. It is the
 * NS4150B's own start-up, silent and then all at once: its datasheet gives
 * 120 ms. Measured on the board with the microphone, a tone already playing
 * through the DAC when the enable goes high is heard from 157.4-159.2 ms on,
 * at full level from the first 5 ms (14 starts), the same whether the
 * amplifier had been off for 20 ms or 10 s. Neither the codec nor its driver
 * adds to it: with the amplifier on, a tone written right behind the codec's
 * wake plays in full. A tone written here starts within one DMA buffer, and
 * its envelope is near silence for its first milliseconds: 165 ms leaves
 * 6 ms over the latest start seen. */
#define AMP_START_US 165000

/* The amplifier runs from 5 V and the codec's DAC from 3.3 V. esp_codec_dev
 * turns these into a fixed hardware gain (20*log10(3.3/5) = -3.6 dB) that it
 * offsets every output volume by; the beeper's volume was tuned with them. */
#define PA_VOLTAGE  5.0f
#define DAC_VOLTAGE 3.3f

static i2s_chan_handle_t s_tx, s_rx;
static bool s_tx_on, s_rx_on;
static const audio_codec_data_if_t *s_data_if;
static esp_codec_dev_handle_t s_mic, s_spk;
static bool s_asleep; /* between board_audio_sleep() and a board_audio_wake() that worked */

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
/* Two moments other tasks ask for (board_amp_ready_us(), board_adc_on_us()),
 * written by whoever puts the path to sleep or wakes it; 64-bit, so under the
 * same lock. */
static int64_t s_amp_ready_us; /* the amplifier passes sound from here on */
/* The amplifier's enable is high (the driver raised it when it opened the DAC). Written by whoever puts the path to
 * sleep or wakes it, read by anyone (board_amp_on()): with the atomics. */
static bool s_amp_on = true;
static int64_t s_adc_on_us;    /* board_audio_wake() last powered the ADC up; 0: up since boot */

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

/* Every pin of the chip that is wired to something on this board
 * (docs/hardware.md has the map), besides the flash and the PSRAM, which
 * ESP-IDF looks after, and USB. */
static const uint8_t s_wired_pins[] = {
    0,                                     /* BOOT: an input, pulled up; in the quiet it wakes the chip */
    4, 5, 6, 7, 11, 12,                    /* the panel's QSPI: SD0-SD3, SCLK, CS (high: not selected) */
    13,                                    /* the panel's TE: an input; the sleeping panel holds it low */
    BOARD_I2C_SCL, BOARD_I2C_SDA,          /* I2C: open drain, high, with the board's pull-ups */
    21,                                    /* the touch chip's interrupt: an input, pulled up; wakes the chip too */
    I2S_MCLK, I2S_BCLK, I2S_WS, I2S_DOUT,  /* to the codec: outputs, still while its channels are stopped */
    I2S_DIN,                               /* from the codec: an input, driven by it */
    PA_ENABLE_GPIO,                        /* the amplifier's enable: an output, as board_audio_sleep() left it */
};

void board_sleep_pins(void)
{
    for (size_t i = 0; i < sizeof(s_wired_pins); i++) {
        (void)gpio_sleep_sel_dis((gpio_num_t)s_wired_pins[i]);
    }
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
                                         esp_codec_dev_type_t dev_type)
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
    }
    return dev;
}

esp_codec_dev_handle_t board_codec_microphone(void)
{
    if (s_mic == NULL) {
        /* The chip in both directions, exposed as an input device. */
        s_mic = new_es8311("microphone", ESP_CODEC_DEV_WORK_MODE_BOTH, ESP_CODEC_DEV_TYPE_IN);
    }
    return s_mic;
}

esp_codec_dev_handle_t board_codec_speaker(void)
{
    if (s_spk == NULL) {
        /* The DAC only, but registered as an IN_OUT device, as Waveshare's
         * reference code does; this is the configuration the board is known
         * to work in alongside the microphone. */
        s_spk = new_es8311("speaker", ESP_CODEC_DEV_WORK_MODE_DAC, ESP_CODEC_DEV_TYPE_IN_OUT);
    }
    return s_spk;
}

/* ---- The audio path asleep and awake (board.h) ----
 *
 * The ES8311 is put in standby and brought back register by register from
 * here, with every transfer's result looked at, and not through its driver's
 * enable(), which cannot be relied on once a transfer fails
 * (espressif/esp_codec_dev 1.5.11, device/es8311/es8311.c):
 *   - a standby that fails leaves the driver taking the chip for enabled, and
 *     its next enable does nothing;
 *   - a start that fails and is tried again leaves the driver's table of
 *     which half is in use wrong for good, and the chip is never powered
 *     down again;
 *   - the start drops the result of its first two writes (the state machine
 *     and the clocks), and of the write that takes the DAC's mute off;
 *   - esp_codec_dev_set_out_vol() and esp_codec_dev_set_in_gain() return OK
 *     whatever became of their write.
 * The I2C bus is shared and a transfer on it does fail now and then (pmic.c
 * and Halo both retry theirs). So the driver's bookkeeping is left alone, as
 * it is from boot (both halves enabled), and the chip's registers are this
 * file's while the path sleeps. */

/* The standby, write for write as the driver's es8311_suspend(): the two
 * volumes down, the ADC, the DAC and the microphone's input off, the analog
 * side and its references off, the state machine and the clocks stopped. */
static const struct {
    uint8_t reg, val;
} CODEC_STANDBY[] = {
    {0x32, 0x00}, {0x17, 0x00}, {0x0E, 0xFF}, {0x12, 0x02}, {0x14, 0x00}, {0x0D, 0xFA}, {0x15, 0x00}, {0x02, 0x10},
    {0x00, 0x00}, {0x00, 0x1F}, {0x01, 0x30}, {0x01, 0x00}, {0x45, 0x00}, {0x0D, 0xFC}, {0x02, 0x00},
};

/* Every register the standby changes, and two more, in the order they are
 * written back: the driver's own order of starting the chip (es8311_start()),
 * behind the clock divider it sets when a handle is opened. They are read
 * before the standby and written back after it, so what comes back is what
 * the driver had set up: this file does not know the values.
 *   0x02 clock divider    0x00 state machine    0x01 clocks
 *   0x17 ADC volume       0x0E ADC and its amplifier    0x12 DAC
 *   0x14 microphone input 0x0D analog side      0x15, 0x45 as the driver's start
 *   0x16 the microphone's gain: the standby leaves it alone, but it has been
 *        lost without a word before (audio_capture.h), so it is written again
 *   0x32 DAC volume       0x31 DAC mute: last, behind the amplifier's enable */
#define CODEC_ANALOG   0x0D
#define CODEC_DAC_MUTE 0x31
static const uint8_t CODEC_KEPT[] = {0x02, 0x00, 0x01, 0x17, 0x0E, 0x12, 0x14, CODEC_ANALOG, 0x15, 0x45,
                                     0x16, 0x32, CODEC_DAC_MUTE};
#define CODEC_KEPT_N (sizeof(CODEC_KEPT) / sizeof(CODEC_KEPT[0]))
static uint8_t s_codec_was[CODEC_KEPT_N]; /* their values under the last standby */

/* A transfer that fails is tried again, as pmic.c tries its own: the bus is
 * shared, and a glitch on it is not the chip gone. Three failures in a row
 * are. (Each failure is in the log: the codec's I2C layer says so.) */
#define CODEC_TRIES 3

static bool codec_write(uint8_t reg, uint8_t val)
{
    for (int i = 0; i < CODEC_TRIES; i++) {
        if (esp_codec_dev_write_reg(s_mic, reg, val) == ESP_CODEC_DEV_OK) {
            return true;
        }
    }
    return false;
}

static bool codec_read(uint8_t reg, uint8_t *val)
{
    for (int i = 0; i < CODEC_TRIES; i++) {
        int v = 0;
        if (esp_codec_dev_read_reg(s_mic, reg, &v) == ESP_CODEC_DEV_OK) {
            *val = (uint8_t)v;
            return true;
        }
    }
    return false;
}

/* True if the chip took all of it. It gives up at the first write the chip
 * does not take: a dead bus costs three timeouts, not forty-five. */
static bool codec_standby(void)
{
    for (size_t i = 0; i < sizeof(CODEC_STANDBY) / sizeof(CODEC_STANDBY[0]); i++) {
        if (!codec_write(CODEC_STANDBY[i].reg, CODEC_STANDBY[i].val)) {
            return false;
        }
    }
    return true;
}

/* Switched on, it starts from the beginning: a tone has to wait for it. */
static void amp_enable(bool on)
{
    (void)gpio_set_level(PA_ENABLE_GPIO, on ? 1 : 0);
    if (on) {
        const int64_t ready_us = esp_timer_get_time() + AMP_START_US;
        portENTER_CRITICAL(&s_rx_lock);
        s_amp_ready_us = ready_us;
        portEXIT_CRITICAL(&s_rx_lock);
    }
    __atomic_store_n(&s_amp_on, on, __ATOMIC_SEQ_CST);
}

esp_err_t board_audio_sleep(bool amp_off)
{
    if (s_asleep) {
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(s_mic != NULL && s_tx_on && s_rx_on, ESP_ERR_INVALID_STATE, TAG,
                        "the audio path is not up");
    /* What the standby is about to change, first, and all of it: if one
     * register cannot be read nothing has been touched yet, the path stays
     * up, and the caller may try again. */
    uint8_t was[CODEC_KEPT_N];
    uint8_t unmuted = 0;
    for (size_t i = 0; i < CODEC_KEPT_N; i++) {
        ESP_RETURN_ON_FALSE(codec_read(CODEC_KEPT[i], &was[i]), ESP_FAIL, TAG,
                            "codec register 0x%02X did not read: not asleep", CODEC_KEPT[i]);
        if (CODEC_KEPT[i] == CODEC_DAC_MUTE) {
            unmuted = was[i];
        }
    }
    memcpy(s_codec_was, was, sizeof(was));

    /* As the driver closes the DAC: muted, the amplifier's enable low, then
     * the chip down. From here on the path ends asleep whatever the chip
     * takes: board_audio_wake() writes every one of these registers again, so
     * a standby that stopped half way costs power until then, and nothing
     * else. */
    bool down = codec_write(CODEC_DAC_MUTE, unmuted | 0x60);
    amp_enable(false);
    down = codec_standby() && down;
    if (!down) {
        ESP_LOGW(TAG, "the codec did not take all of its standby; the next wake sets it up again");
    }
    /* Then its clocks. */
    (void)i2s_channel_disable(s_rx);
    (void)i2s_channel_disable(s_tx);
    s_rx_on = s_tx_on = false;
    /* The amplifier back on, unless it is to sleep too. Off, the first tone
     * after a wake cannot sound for AMP_START_US: a press out of the dark gets
     * its tone, and its recording its start, that much later. It went down
     * with the DAC, which hides whatever the DAC's power-down puts on its
     * output, and it starts again now, with nothing to play. */
    if (!amp_off) {
        amp_enable(true);
    }
    s_asleep = true;
    return ESP_OK;
}

esp_err_t board_audio_wake(void)
{
    if (!s_asleep) {
        return ESP_OK;
    }
    /* I2S's transmit side first: the codec's state machine runs from MCLK,
     * and the pair's clocks are this channel's.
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
    static const int16_t silence[1];
    size_t loaded = 0;
    esp_err_t err = i2s_channel_preload_data(s_tx, silence, sizeof(silence), &loaded);
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_tx);
    }
    ESP_RETURN_ON_ERROR(err, TAG, "I2S%d did not start again", (int)I2S_PORT);
    s_tx_on = true;

    /* The amplifier first, if it slept too: its 160 ms start from here, not
     * from behind the codec's 5 ms. It is silent while it starts, so the DAC
     * coming up meanwhile cannot be heard; the driver's own order (behind
     * the DAC, before its mute comes off) only needs the mute to come off
     * last, which it still does. */
    const bool amp_was_on = board_amp_on();
    if (!amp_was_on) {
        amp_enable(true);
    }

    /* The chip as it was (CODEC_KEPT). */
    bool up = true;
    int64_t adc_on_us = 0;
    for (size_t i = 0; i < CODEC_KEPT_N && up; i++) {
        up = codec_write(CODEC_KEPT[i], s_codec_was[i]);
        if (CODEC_KEPT[i] == CODEC_ANALOG) {
            adc_on_us = esp_timer_get_time();
        }
    }
    /* The microphone's side last, with the ADC already running: its queue
     * then holds nothing from before the chip was up, and its clock is told
     * where the count stands (nothing finished while the channel was
     * stopped), so that every buffer is timed exactly however late the
     * capture task comes to read (core/tonegate.h). */
    if (up) {
        portENTER_CRITICAL(&s_rx_lock);
        miclock_restart(&s_miclock, s_rx_done, s_rx_dropped);
        s_adc_on_us = adc_on_us;
        portEXIT_CRITICAL(&s_rx_lock);
        up = i2s_channel_enable(s_rx) == ESP_OK;
    }
    if (!up) {
        /* Not up, then nothing of it is left running: the chip back down as
         * far as it will go, the clocks stopped, asleep as before. A later
         * call starts from the beginning. */
        ESP_LOGE(TAG, "the audio path did not wake: the codec or I2S%d did not answer", (int)I2S_PORT);
        (void)codec_standby();
        if (!amp_was_on) {
            amp_enable(false);
        }
        (void)i2s_channel_disable(s_tx);
        s_tx_on = false;
        return ESP_FAIL;
    }
    s_rx_on  = true;
    s_asleep = false;
    return ESP_OK;
}

esp_err_t board_audio_amp(bool on)
{
    ESP_RETURN_ON_FALSE(s_asleep, ESP_ERR_INVALID_STATE, TAG, "the audio path is up: the amplifier is its own");
    if (on != board_amp_on()) {
        amp_enable(on);
    }
    return ESP_OK;
}

bool board_amp_on(void) { return __atomic_load_n(&s_amp_on, __ATOMIC_SEQ_CST); }

int64_t board_amp_ready_us(void)
{
    portENTER_CRITICAL(&s_rx_lock);
    const int64_t at = s_amp_ready_us;
    portEXIT_CRITICAL(&s_rx_lock);
    return at;
}

int64_t board_adc_on_us(void)
{
    portENTER_CRITICAL(&s_rx_lock);
    const int64_t at = s_adc_on_us;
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
