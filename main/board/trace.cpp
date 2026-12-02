#include "board/trace.h"

#if CONFIG_WEATHER_WAKE_TRACE
#include <cstddef>
#include <cstdio>

#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace trace {
namespace {

const char* causeName = "?";
const char* pathName = "idle";
const char* resultName = "ok";
int64_t radioSince = -1, radioUs = 0, connectUs = 0;
uint16_t supplyMv = 0;

}  // namespace

void cause(const char* name) { causeName = name; }
void path(const char* name) { pathName = name; }
void result(const char* name) { resultName = name; }
void millivolts(uint16_t mv) { supplyMv = mv; }

void radioOn() {
  if (radioSince < 0) radioSince = esp_timer_get_time();
}

void radioOff() {
  if (radioSince < 0) return;
  radioUs += esp_timer_get_time() - radioSince;
  radioSince = -1;
}

void connected() {
  if (radioSince >= 0 && !connectUs) connectUs = esp_timer_get_time() - radioSince;
}

void emit(int64_t sleepUs) {
  radioOff();
  // One token per field: reasons such as "abnormal reset" lose their spaces.
  char outcome[40];
  size_t n = 0;
  for (const char* p = resultName; *p && n + 1 < sizeof(outcome); ++p) outcome[n++] = *p == ' ' ? '_' : *p;
  outcome[n] = 0;
  printf("IP29_WAKE/1 cause=%s path=%s awake_ms=%lld radio_ms=%lld conn_ms=%lld result=%s mv=%u heap_min=%u "
         "stack_min=%u sleep_s=%lld\n",
         causeName, pathName, static_cast<long long>(esp_timer_get_time() / 1000),
         static_cast<long long>(radioUs / 1000), static_cast<long long>(connectUs / 1000), outcome,
         static_cast<unsigned>(supplyMv), static_cast<unsigned>(esp_get_minimum_free_heap_size()),
         static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)), static_cast<long long>(sleepUs / 1000000));
  fflush(stdout);
}

}  // namespace trace
#endif
