#include "sdkconfig.h"
#if CONFIG_WEATHER_DIAGNOSTICS
#define LOG_LOCAL_LEVEL ESP_LOG_INFO
#endif
#include "board/battery.h"

#include <algorithm>
#include <array>

#include "board/battery_level.h"
#include "board/board.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

namespace battery {
namespace {

const char* const TAG = "battery";
constexpr adc_atten_t kAtten = ADC_ATTEN_DB_12;  // 0..~2.5 V: a full cell gives 2.1 V
constexpr size_t kSamples = 16;
constexpr size_t kTrim = 4;  // drop the 4 lowest and 4 highest

// Calibrated millivolts at the cell (divider undone); kClipped when the pin is
// above the ADC range; -1 on any ADC error.
constexpr int kClipped = -2;
int cellMillivolts() {
  adc_unit_t unitId{};
  adc_channel_t channel{};
  if (adc_oneshot_io_to_channel(board::kBatteryAdc, &unitId, &channel) != ESP_OK || unitId != ADC_UNIT_1) return -1;
  adc_oneshot_unit_handle_t unit = nullptr;
  adc_oneshot_unit_init_cfg_t unitConfig{};
  unitConfig.unit_id = unitId;
  unitConfig.ulp_mode = ADC_ULP_MODE_DISABLE;
  if (adc_oneshot_new_unit(&unitConfig, &unit) != ESP_OK) return -1;

  int result = -1;
  adc_cali_handle_t calibration = nullptr;
  adc_oneshot_chan_cfg_t channelConfig{};
  channelConfig.atten = kAtten;
  channelConfig.bitwidth = ADC_BITWIDTH_DEFAULT;
  adc_cali_curve_fitting_config_t caliConfig{};
  caliConfig.unit_id = unitId;
  caliConfig.chan = channel;
  caliConfig.atten = kAtten;
  caliConfig.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_oneshot_config_channel(unit, channel, &channelConfig) == ESP_OK &&
      adc_cali_create_scheme_curve_fitting(&caliConfig, &calibration) == ESP_OK) {
    std::array<int, kSamples> raw{};
    int discard = 0;
    // Discard two conversions while the sampling capacitor settles on the divider.
    bool ok = adc_oneshot_read(unit, channel, &discard) == ESP_OK && adc_oneshot_read(unit, channel, &discard) == ESP_OK;
    for (size_t i = 0; ok && i < raw.size(); ++i) {
      ok = adc_oneshot_read(unit, channel, &raw[i]) == ESP_OK;
      esp_rom_delay_us(2000);
    }
    if (ok) {
      std::sort(raw.begin(), raw.end());
      int sum = 0;
      for (size_t i = kTrim; i < raw.size() - kTrim; ++i) sum += raw[i];
      const int count = static_cast<int>(raw.size() - 2 * kTrim);
      const int trimmed = (sum + count / 2) / count;
      int adcMv = 0;
      // A full-scale conversion is a clipped input, not a voltage.
      if (trimmed >= 4095) result = kClipped;
      else if (adc_cali_raw_to_voltage(calibration, trimmed, &adcMv) == ESP_OK && adcMv > 0)
        result = (adcMv * CONFIG_WEATHER_BATTERY_SCALE_X1000 + 500) / 1000;
      ESP_LOGI(TAG, "ADC raw=%d calibrated=%d mV cell=%d mV", trimmed, adcMv, result);
    }
  }
  if (calibration) adc_cali_delete_scheme_curve_fitting(calibration);
  adc_oneshot_del_unit(unit);
  return result;
}

}  // namespace

Reading sample() {
  Reading reading;
  const int mv = cellMillivolts();
  reading.clipped = mv == kClipped;
  reading.millivolts = mv > 0 ? static_cast<uint16_t>(std::min(mv, 0xFFFF)) : 0;
  reading.valid = plausible(mv);
  return reading;
}

}  // namespace battery
