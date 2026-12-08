// The bodies behind shim/Arduino.h. Each mirrors arduino-esp32 3.3.11 for the ESP32-S3.
#include "Arduino.h"

#include <fcntl.h>
#include <unistd.h>

#include "driver/temperature_sensor.h"
#include "esp_private/esp_timer_private.h"
#include "soc/rtc.h"

// ---------- CPU clock (esp32-hal-cpu.c). On the S3 the APB clock stays 80 MHz at 80/160/240, the FreeRTOS tick
// comes from the systimer, so the switch is just this. This must be the only code that switches it. ESP-IDF's power
// management (CONFIG_PM_ENABLE) is a second master if it is given a range of frequencies: it then raises the clock
// to its maximum at every interrupt and lowers it whenever both cores idle, whatever was set here. VocaKey has it on
// for the light sleep alone and configures it with one frequency for every mode (main/sleep_gate.c), and it then
// never writes the clock: it compares the frequencies of its own table, which are all the same. The sleep itself
// (esp_light_sleep_start) reads the clock on its way in and puts that back on its way out, so a chip that went to
// sleep at 80 MHz wakes at 80. Do not call esp_pm_configure() with a range, or CONFIG_PM_DFS_INIT_AUTO.
// Between 80 and 240 MHz (both from the PLL) these are the registers ESP-IDF's own frequency switching writes on the
// S3 (esp_pm, pm_impl.c do_switch(): the CCOMPARE update is for a CCOUNT tick, the flash and PSRAM speed change for an
// XTAL clock), under the same lock, esp_timer's. When it happens is not ESP-IDF's: its scaling holds the maximum while
// either core runs anything (it lowers the clock once both are idle, and raises it in the interrupt that ends an
// idle), so no busy-wait ever spans a switch; this one comes whenever the caller says. A busy-wait that spans it and
// counts CPU cycles (esp_rom_delay_us(): the switch updates its rate, not the end a wait already counts to) ends early,
// up to 3x on 80 -> 240, or 3x late on 240 -> 80 (docs/hardware.md: a residual risk). The lock also makes it one
// switch at a time, the look and the switch together: Halo switches from its frame task, VocaKey from others (ui.h,
// ui_full_speed())
bool setCpuFrequencyMhz(uint32_t mhz) {
  rtc_cpu_freq_config_t cur, conf;
  if (!rtc_clk_cpu_freq_mhz_to_config(mhz, &conf)) return false;
  esp_timer_private_lock();
  rtc_clk_cpu_freq_get_config(&cur);
  if (cur.freq_mhz != mhz) rtc_clk_cpu_freq_set_config_fast(&conf);
  esp_timer_private_unlock();
  return true;
}

uint32_t getCpuFrequencyMhz(void) {
  rtc_cpu_freq_config_t conf;
  rtc_clk_cpu_freq_get_config(&conf);
  return conf.freq_mhz;
}

// ---------- Chip temperature (esp32-hal-misc.c): the driver installed on first use ----------
float temperatureRead(void) {
  static temperature_sensor_handle_t ts;
  static bool tried;
  if (!tried) {
    tried = true;
    temperature_sensor_config_t c = TEMPERATURE_SENSOR_CONFIG_DEFAULT(10, 50);
    if (temperature_sensor_install(&c, &ts) != ESP_OK || temperature_sensor_enable(ts) != ESP_OK) ts = nullptr;
  }
  float t = NAN;
  if (ts) temperature_sensor_get_celsius(ts, &t);
  return t;
}

// ---------- pinMode (esp32-hal-gpio.c, without the peripheral manager) ----------
void pinMode(uint8_t pin, uint8_t mode) {
  gpio_config_t c = {};
  c.pin_bit_mask = 1ULL << pin;
  c.mode = (mode & 0x02) ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT;
  c.pull_up_en = (mode & 0x04) ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
  c.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&c);
}

// ---------- Serial over stdio, for bring-up. stdio is text (the VFS turns \n into \r\n), so Halo's binary dumps
// (shot, trace dump, rec dump) come out mangled: an app defines these two (C linkage) to give Halo a raw channel,
// e.g. tinyusb_cdcacm_write_queue / tinyusb_cdcacm_read on VocaKey's CDC port ----------
extern "C" __attribute__((weak)) size_t halo_serial_out(const uint8_t *buf, size_t n) {
  const size_t w = fwrite(buf, 1, n, stdout);
  fflush(stdout);
  return w;
}
extern "C" __attribute__((weak)) int halo_serial_in(void) {  // a byte, or -1 if none is waiting; never blocks
  // Re-asserted every call: the console can be re-targeted at run time (VocaKey moves it to TinyUSB CDC), and a
  // blocking read here would hang halo_loop()
  const int fl = fcntl(STDIN_FILENO, F_GETFL);
  if (fl >= 0 && !(fl & O_NONBLOCK)) fcntl(STDIN_FILENO, F_SETFL, fl | O_NONBLOCK);
  uint8_t c;
  return read(STDIN_FILENO, &c, 1) == 1 ? c : -1;
}

ShimSerial Serial;

void ShimSerial::begin(unsigned long) {}  // the console is the app's (ESP-IDF set it up before app_main)

size_t ShimSerial::write(const uint8_t *buf, size_t n) {
  return n ? halo_serial_out(buf, n) : 0;
}

size_t ShimSerial::printf(const char *fmt, ...) {
  char small[256];
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(small, sizeof(small), fmt, ap);
  va_end(ap);
  if (n < 0) return 0;
  if ((size_t)n < sizeof(small)) return write((const uint8_t *)small, n);
  char *big = (char *)malloc(n + 1);
  if (!big) return 0;
  va_start(ap, fmt);
  vsnprintf(big, n + 1, fmt, ap);
  va_end(ap);
  const size_t w = write((const uint8_t *)big, n);
  free(big);
  return w;
}

int ShimSerial::available() {
  if (peeked_ < 0) peeked_ = halo_serial_in();
  return peeked_ >= 0;
}

int ShimSerial::read() {
  available();
  const int c = peeked_;
  peeked_ = -1;
  return c;
}

void ShimSerial::flush() {
  fflush(stdout);
}
