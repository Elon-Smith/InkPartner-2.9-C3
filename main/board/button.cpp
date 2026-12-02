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
uint8_t queued = 0;
bool queueShorts = false;
bool frozen = true;
esp_timer_handle_t timer = nullptr;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
void queueLocked() {
  if (queueShorts && queued < kMaxQueued) ++queued;
}
void sampleLocked() {
  if (frozen) return;
  const Event event = detector.sample(nowMs(), gpio_get_level(board::kButton) == 0);
  if (event == Event::Short && context == Context::Updating) queueLocked();  // merged when not queueing
  else pending = merge(pending, event, context);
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
  queued = saved.queued > kMaxQueued ? kMaxQueued : saved.queued;
  queueShorts = false;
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
  if (next == Context::Updating && pending == Event::Short) {
    pending = Event::None;
    queueLocked();
  }
  portEXIT_CRITICAL(&lock);
}
void setQueueShorts(bool enabled) {
  portENTER_CRITICAL(&lock);
  queueShorts = enabled;
  if (!enabled) queued = 0;
  portEXIT_CRITICAL(&lock);
}
uint8_t takeQueued() {
  portENTER_CRITICAL(&lock);
  sampleLocked();
  const uint8_t result = queued;
  queued = 0;
  portEXIT_CRITICAL(&lock);
  return result;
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
      // Counted presses wake the device right after sleeping (pending Short)
      // and carry the rest; a long press (setup) wins over them.
      saved.queued = 0;
      if (queued && pending == Event::None) { saved.pending = Event::Short; saved.queued = queued - 1; }
      else if (queued && pending == Event::Short) saved.queued = queued;
      queued = 0;
      saved.waitingForRelease = detector.suppressRelease() && gpio_get_level(board::kButton) == 0;
    }
    portEXIT_CRITICAL(&lock);
    if (!wait) break;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (timer) esp_timer_stop(timer);
}
}  // namespace button
