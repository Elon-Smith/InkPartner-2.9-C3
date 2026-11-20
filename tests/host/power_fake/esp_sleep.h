#pragma once
#include <cstdint>
using esp_err_t=int;
enum esp_sleep_wakeup_cause_t {ESP_SLEEP_WAKEUP_UNDEFINED,ESP_SLEEP_WAKEUP_TIMER,ESP_SLEEP_WAKEUP_GPIO,ESP_SLEEP_WAKEUP_ALL};
enum esp_deepsleep_gpio_wake_up_mode_t {ESP_GPIO_WAKEUP_GPIO_LOW,ESP_GPIO_WAKEUP_GPIO_HIGH};
constexpr esp_err_t ESP_ERR_SLEEP_REJECT=0x103,ESP_ERR_SLEEP_TOO_SHORT_SLEEP_DURATION=0x102;
esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause();
uint32_t esp_sleep_get_wakeup_causes();
int esp_sleep_disable_wakeup_source(esp_sleep_wakeup_cause_t);
int esp_sleep_enable_timer_wakeup(uint64_t);
int esp_deep_sleep_enable_gpio_wakeup(uint64_t,esp_deepsleep_gpio_wake_up_mode_t);
int esp_sleep_enable_gpio_wakeup();
int esp_light_sleep_start();
[[noreturn]] void esp_deep_sleep_start();
