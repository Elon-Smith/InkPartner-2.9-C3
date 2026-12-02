#include "board/power.h"
#include <initializer_list>
#include <sys/time.h>

#include "board/backstop.h"
#include "board/board.h"
#include "board/button.h"
#include "board/health.h"
#include "board/retained.h"
#include "board/trace.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_ESP_SLEEP_GPIO_ENABLE_INTERNAL_RESISTORS
#error "Disable automatic sleep GPIO resistors: GPIO0 needs a pull-up for HIGH release wake too"
#endif

namespace power {
namespace {

const char* const TAG = "power";
constexpr gpio_num_t kHeldPins[] = {board::kEpdCs, board::kEpdRst, board::kEpdDc, board::kEpdSclk,
                                    board::kEpdMosi};
constexpr uint32_t kBackstopMarginMs = 15000;
constexpr uint64_t kHandoffSleepUs = 1000000;
esp_timer_handle_t watchdog = nullptr;
void (*watchdogAction)() = nullptr;
bool lightSleepUsable = true;

void output(gpio_num_t pin, int level) {
  gpio_set_level(pin, level);
  gpio_set_direction(pin, GPIO_MODE_OUTPUT);
  gpio_set_pull_mode(pin, GPIO_FLOATING);
}

[[noreturn]] void enterDeepSleep() {
  backstop::disarm();
  esp_deep_sleep_start();
}

// Timer task. The main task may be in the middle of an SPI transfer or a
// Wi-Fi call, so neither is touched here: the pins are held as they are and
// the next boot cleans up on the main task (see armWatchdog in power.h).
void onWatchdog(void*) {
  ESP_LOGE(TAG, "wake budget exceeded");
  health::setPending(health::Fault::WakeTimeout);
  if (watchdogAction) watchdogAction();
  retained::state().forceWeather = true;
  retained::save();
  for (gpio_num_t pin : kHeldPins) gpio_hold_en(pin);
  gpio_deep_sleep_hold_en();
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  esp_sleep_enable_timer_wakeup(kHandoffSleepUs);
  enterDeepSleep();
}

}  // namespace

void begin() {
  lightSleepUsable = true;  // a light-sleep API failure only lasts one boot
  // Set the latch before releasing the hold so RST never glitches low and
  // resets a panel that might still be refreshing.
  for (gpio_num_t pin : {board::kEpdCs, board::kEpdRst, board::kEpdDc}) output(pin, 1);
  for (gpio_num_t pin : {board::kEpdSclk, board::kEpdMosi}) output(pin, 0);
  for (gpio_num_t pin : kHeldPins) gpio_hold_dis(pin);
  gpio_deep_sleep_hold_dis();
  gpio_set_direction(board::kEpdBusy, GPIO_MODE_INPUT);
  gpio_hold_dis(board::kButton);
  gpio_set_direction(board::kButton, GPIO_MODE_INPUT);
  gpio_set_pull_mode(board::kButton, GPIO_PULLUP_ONLY);
#if CONFIG_WEATHER_DYNAMIC_FREQUENCY
  const esp_pm_config_t pm = {.max_freq_mhz = 160, .min_freq_mhz = 40,
                              .light_sleep_enable = false};
  ESP_ERROR_CHECK(esp_pm_configure(&pm));
#endif
}

WakeSource wakeSource() {
  switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_UNDEFINED: return WakeSource::None;
    case ESP_SLEEP_WAKEUP_TIMER: return WakeSource::Timer;
    case ESP_SLEEP_WAKEUP_GPIO: return WakeSource::Button;
    default: return WakeSource::Other;
  }
}

bool buttonWake() { return esp_sleep_get_wakeup_causes() & (1UL << ESP_SLEEP_WAKEUP_GPIO); }
bool timerWake() { return esp_sleep_get_wakeup_causes() & (1UL << ESP_SLEEP_WAKEUP_TIMER); }
int64_t clockUs() {
  timeval tv{};
  gettimeofday(&tv, nullptr);
  return static_cast<int64_t>(tv.tv_sec) * 1000000 + tv.tv_usec;
}

Wake wakeReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_DEEPSLEEP: return Wake::DeepSleep;
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_SW: return Wake::Abnormal;
    case ESP_RST_BROWNOUT: return Wake::Brownout;
    default: return Wake::PowerOn;
  }
}

const char* resetReasonName() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt-wdt";
    case ESP_RST_TASK_WDT: return "task-wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deep-sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    default: return "other";
  }
}

bool resetWasWatchdog() {
  const esp_reset_reason_t reason = esp_reset_reason();
  return reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
}

void armWatchdog(uint32_t ms, void (*onTimeout)()) {
  watchdogAction = onTimeout;
  if (!watchdog) {
    const esp_timer_create_args_t args = {.callback = onWatchdog, .arg = nullptr,
                                          .dispatch_method = ESP_TIMER_TASK, .name = "wake_wdt",
                                          .skip_unhandled_events = true};
    if (esp_timer_create(&args, &watchdog) != ESP_OK) {
      // No software timer: the hardware watchdog alone still ends the wake.
      ESP_LOGE(TAG, "wake watchdog timer unavailable; RTC watchdog only");
      watchdog = nullptr;
      backstop::arm(ms);
      return;
    }
  }
  esp_timer_stop(watchdog);
  esp_timer_start_once(watchdog, static_cast<uint64_t>(ms) * 1000ULL);
  // Later than the software timer by a fixed margin plus 1/16 of the budget,
  // so clock tolerance never lets the hardware watchdog win the race.
  backstop::arm(ms + kBackstopMarginMs + ms / 16);
}

bool lightSleep(uint32_t ms, int wakePin, bool wakeHigh) {
  if (!lightSleepUsable || ms == 0) return false;
  // The UART clock stops in light sleep: finish pending console output.
  uart_wait_tx_idle_polling(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM));
  // IDF's sleep GPIO workaround isolates every pad during light sleep. Keep
  // the panel control lines (CS high, RST, DC, idle SCLK/MOSI) as driven, so
  // a refreshing controller never sees a floating RST or CS.
  for (gpio_num_t pin : kHeldPins) gpio_sleep_sel_dis(pin);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  esp_err_t err = esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(ms) * 1000ULL);
  const bool pinWake = wakePin >= 0;
  if (err == ESP_OK && pinWake) {
    err = gpio_wakeup_enable(static_cast<gpio_num_t>(wakePin), wakeHigh ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL);
    if (err == ESP_OK) err = esp_sleep_enable_gpio_wakeup();
  }
  if (err == ESP_OK) err = esp_light_sleep_start();
  if (pinWake) {
    gpio_wakeup_disable(static_cast<gpio_num_t>(wakePin));
    gpio_set_intr_type(static_cast<gpio_num_t>(wakePin), GPIO_INTR_DISABLE);
  }
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  // Restore the default sleep selection so deep sleep stays exactly as before.
  for (gpio_num_t pin : kHeldPins) gpio_sleep_sel_en(pin);
  if (err == ESP_OK) return true;
  // REJECT: the wake level was already present (BUSY ready). TOO_SHORT: the
  // sleep overhead exceeds the interval. Both just use the normal wait now.
  if (err != ESP_ERR_SLEEP_REJECT && err != ESP_ERR_SLEEP_TOO_SHORT_SLEEP_DURATION) {
    lightSleepUsable = false;
    ESP_LOGW(TAG, "light sleep unavailable (0x%x); using normal waits", static_cast<unsigned>(err));
  }
  return false;
}

static void prepareSleep(int64_t deadline) {
  if (watchdog) esp_timer_stop(watchdog);
  auto& input = retained::state().button;
  button::prepareSleep(input);
  input.timerDeadlineUs = deadline;
  retained::save();
  esp_wifi_stop();
  trace::emit(deadline ? deadline - clockUs() : 0);
  uart_wait_tx_idle_polling(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM));
  gpio_set_level(board::kEpdCs, 1);
  for (gpio_num_t pin : kHeldPins) {
    gpio_set_pull_mode(pin, GPIO_FLOATING);
    gpio_hold_en(pin);
  }
  gpio_deep_sleep_hold_en();
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  gpio_set_pull_mode(board::kButton, GPIO_PULLUP_ONLY);
  ESP_ERROR_CHECK(esp_deep_sleep_enable_gpio_wakeup(1ULL << board::kButton,
      input.waitingForRelease ? ESP_GPIO_WAKEUP_GPIO_HIGH : ESP_GPIO_WAKEUP_GPIO_LOW));
  // A press arriving at the sleep boundary is replayed after a 1ms internal
  // handoff. There is no panel/network work from the sampling task.
  if (input.pending != button::Event::None) esp_sleep_enable_timer_wakeup(1000);
  else if (deadline) {
    const int64_t left = deadline - clockUs();
    esp_sleep_enable_timer_wakeup(left > 1000 ? static_cast<uint64_t>(left) : 1000);
  }
}

void deepSleep(uint32_t seconds) {
  deepSleepUntil(clockUs() + static_cast<int64_t>(seconds) * 1000000 + (seconds ? 0 : 1000));
}

void deepSleepUntil(int64_t deadlineUs) {
  prepareSleep(deadlineUs);
  enterDeepSleep();
}

void deepSleepButton() {
  prepareSleep(0);
  enterDeepSleep();
}

void deepSleepShipping() {
  if (watchdog) esp_timer_stop(watchdog);
  auto& input = retained::state().button;
  button::prepareSleep(input);
  input.pending = button::Event::None; // an input during production is not activation
  input.timerDeadlineUs = 0;
  retained::save();
  esp_wifi_stop();
  uart_wait_tx_idle_polling(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM));
  gpio_set_level(board::kEpdCs, 1);
  for (gpio_num_t pin : kHeldPins) {
    gpio_set_pull_mode(pin, GPIO_FLOATING);
    gpio_hold_en(pin);
  }
  gpio_deep_sleep_hold_en();
  ESP_ERROR_CHECK(esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL));
  gpio_set_pull_mode(board::kButton, GPIO_PULLUP_ONLY);
  ESP_ERROR_CHECK(esp_deep_sleep_enable_gpio_wakeup(1ULL << board::kButton,
      input.waitingForRelease ? ESP_GPIO_WAKEUP_GPIO_HIGH : ESP_GPIO_WAKEUP_GPIO_LOW));
  enterDeepSleep();
}

}  // namespace power
