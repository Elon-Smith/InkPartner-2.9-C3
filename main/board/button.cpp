#include "board/button.h"
#include "board/board.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace button {
namespace {
Detector detector;
Context context = Context::Normal;
Event pending = Event::None;
bool frozen = true;
esp_timer_handle_t timer = nullptr;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
void sampleLocked() {
  if (!frozen) pending = merge(pending, detector.sample(nowMs(), gpio_get_level(board::kButton) == 0), context);
}
void tick(void*) {
  portENTER_CRITICAL(&lock);
  sampleLocked();
  portEXIT_CRITICAL(&lock);
}
bool cancel(void*) {
  portENTER_CRITICAL(&lock);
  const bool result = pending == Event::Long || (context == Context::Portal && pending == Event::Short);
  portEXIT_CRITICAL(&lock);
  return result;
}
}
void begin(bool gpioPress, const Retained& saved) {
  portENTER_CRITICAL(&lock);
  context = Context::Normal; pending = saved.pending; frozen = false;
  detector.reset(nowMs(), gpio_get_level(board::kButton) == 0,
                 gpioPress && saved.pending == Event::None, saved.waitingForRelease);
  portEXIT_CRITICAL(&lock);
  if (!timer) {
    const esp_timer_create_args_t args = {.callback = tick, .arg = nullptr,
      .dispatch_method = ESP_TIMER_TASK, .name = "button", .skip_unhandled_events = true};
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
  }
  ESP_ERROR_CHECK(esp_timer_start_periodic(timer, 10000));
}
void setContext(Context next) {
  portENTER_CRITICAL(&lock);
  sampleLocked();
  context = next;
  if (next == Context::Updating && pending == Event::Short) pending = Event::None;
  portEXIT_CRITICAL(&lock);
}
Event peek() {
  portENTER_CRITICAL(&lock);
  sampleLocked();
  const Event result = pending;
  portEXIT_CRITICAL(&lock);
  return result;
}
Event take() {
  portENTER_CRITICAL(&lock);
  sampleLocked();
  const Event result = pending; pending = Event::None;
  portEXIT_CRITICAL(&lock);
  return result;
}
Event settle() {
  for (;;) {
    portENTER_CRITICAL(&lock);
    sampleLocked();
    const bool wait = !frozen && (detector.unresolved() || detector.settlingRelease()) && pending == Event::None;
    portEXIT_CRITICAL(&lock);
    if (!wait) return take();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
operation::Cancel cancellation() { return {cancel, nullptr}; }
void prepareSleep(Retained& saved) {
  for (;;) {
    portENTER_CRITICAL(&lock);
    sampleLocked();
    const bool wait = !frozen && (detector.unresolved() || detector.settlingRelease()) && pending == Event::None;
    if (!wait) {
      frozen = true;
      saved.pending = pending;
      saved.waitingForRelease = detector.suppressRelease() && gpio_get_level(board::kButton) == 0;
    }
    portEXIT_CRITICAL(&lock);
    if (!wait) break;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (timer) esp_timer_stop(timer);
}
}  // namespace button
