#include "board/backstop.h"

#include <cstdint>

#include "esp_private/esp_clk.h"
#include "hal/wdt_hal.h"
#include "soc/rtc.h"

namespace backstop {

// Same sequence as ESP-IDF's own panic handler (esp_system/panic.c), but
// with the calibrated slow-clock period: the internal RC oscillator runs
// about 13% faster than its nominal 136 kHz on Board1 (measured 2026-12-02:
// a nominal 90 s expired after 78 s), which would end a 10-minute setup
// window early.
void arm(uint32_t ms) {
  wdt_hal_context_t rwdt = RWDT_HAL_CONTEXT_DEFAULT();
  wdt_hal_init(&rwdt, WDT_RWDT, 0, false);
  const uint64_t us = static_cast<uint64_t>(ms) * 1000ULL;
  const uint32_t calibration = esp_clk_slowclk_cal_get();
  uint64_t cycles = calibration ? rtc_time_us_to_slowclk(us, calibration)
                                : us * rtc_clk_slow_freq_get_hz() / 1000000ULL;
  if (cycles > UINT32_MAX) cycles = UINT32_MAX;
  const uint32_t ticks = static_cast<uint32_t>(cycles);
  wdt_hal_write_protect_disable(&rwdt);
  wdt_hal_config_stage(&rwdt, WDT_STAGE0, ticks, WDT_STAGE_ACTION_RESET_RTC);
  wdt_hal_enable(&rwdt);
  wdt_hal_write_protect_enable(&rwdt);
}

void disarm() {
  wdt_hal_context_t rwdt = RWDT_HAL_CONTEXT_DEFAULT();
  wdt_hal_write_protect_disable(&rwdt);
  wdt_hal_disable(&rwdt);
  wdt_hal_write_protect_enable(&rwdt);
}

}  // namespace backstop
