#pragma once
// Board pin map (menuconfig "Weather station" -> "Board pins"); defaults are
// Board1: ESP32-C3, CH343 UART0, battery behind a DC-DC, 2:1 battery divider
// on GPIO1; no VBUS/charger sense, RTC chip, sensor or EPD power switch.
#include "driver/gpio.h"
#include "sdkconfig.h"

namespace board {

constexpr gpio_num_t kEpdSclk = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_EPD_SCLK);
constexpr gpio_num_t kEpdMosi = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_EPD_MOSI);
constexpr gpio_num_t kEpdCs = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_EPD_CS);
constexpr gpio_num_t kEpdDc = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_EPD_DC);
constexpr gpio_num_t kEpdRst = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_EPD_RST);
constexpr gpio_num_t kEpdBusy = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_EPD_BUSY);
constexpr gpio_num_t kButton = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_BUTTON);
constexpr gpio_num_t kBatteryAdc = static_cast<gpio_num_t>(CONFIG_WEATHER_PIN_BATTERY_ADC);

}  // namespace board
