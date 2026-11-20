// Panel probe for screens drawn before a configuration names the panel.
//
// EPD_2IN9D (UC8151-style) drives BUSY low only while busy and reports idle
// (high) after GET_STATUS 0x71. HINK-E029A01 (SSD16xx-style) has the opposite
// polarity: low when idle, high while a 0x22/0x20 sequence runs. The probe
// only sends commands both controllers tolerate: 0x71 is undefined on
// SSD16xx; on UC8151 0x22 is a register-LUT write and 0x20 an empty LUT
// write, both cleared by the 2.9D init's own resets and unused by its OTP
// waveform. No power-on or refresh command is sent to either controller.
#include "epd/panel.h"

#if defined(ESP_PLATFORM)
#include "esp_log.h"
#endif

namespace epd {
namespace {

constexpr uint32_t kSettleMs = 20;   // same post-reset wait as the 2.9D init
constexpr uint32_t kRiseMs = 50;     // SSD16xx asserts BUSY right after 0x20
constexpr uint32_t kPulseMs = 500;   // clock/analog enable completes well before

void log(bool idleHigh, int rise, int fall, Model model) {
#if defined(ESP_PLATFORM)
  ESP_LOGI("epd_detect", "idle=%d rise=%dms fall=%dms -> %s", idleHigh, rise, fall,
           model == Model::Wx29 ? "wx29" : "epd2in9d");
#else
  (void)idleHigh, (void)rise, (void)fall, (void)model;
#endif
}

}  // namespace

Model detectModel(Bus& bus) {
  bus.setReset(false);
  bus.delayMs(10);
  bus.setReset(true);
  bus.delayMs(kSettleMs);
  bus.command(0x71);
  if (bus.busyHigh()) {
    log(true, -1, -1, Model::Epd2in9d);
    return Model::Epd2in9d;
  }
  bus.send(0x22, {0xc0});  // SSD16xx: enable clock and analog
  bus.command(0x20);
  const uint32_t started = bus.millis();
  int rise = -1;
  while (bus.millis() - started < kPulseMs) {
    const int at = static_cast<int>(bus.millis() - started);
    if (bus.busyHigh()) {
      if (rise < 0) rise = at;
    } else if (rise >= 0) {
      log(false, rise, at, Model::Wx29);
      return Model::Wx29;
    } else if (at >= static_cast<int>(kRiseMs)) {
      break;  // never asserted: not an SSD16xx
    }
    bus.delayMs(1);
  }
  log(false, rise, -1, Model::Epd2in9d);
  return Model::Epd2in9d;
}

}  // namespace epd
