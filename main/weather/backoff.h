#pragma once
// Retry policies for the weather source and
// the network (Wi-Fi/time). All state lives in RTC memory (RetainedState).
// Pure C++ (host-tested).
#include <cstdint>

#include "weather/weather_parse.h"

struct WeatherBackoff {
  uint8_t failureClass = 0;  // weather::Failure
  uint8_t failureCount = 0;  // 0 = inactive
  uint32_t retryNotBefore = 0;
  uint32_t configHash = 0;
};

struct NetworkRetry {
  uint8_t failures = 0;  // 0 = inactive
  uint32_t dueUnix = 0;  // valid when the clock is trusted
};

namespace backoff {

// True while a configuration/permanent error blocks requests, or a timed
// backoff has not expired. A record for another source/area is discarded.
bool weatherBlocked(WeatherBackoff& b, uint32_t configHash, bool timeValid, uint32_t now);
void recordWeather(WeatherBackoff& b, weather::Failure failure, uint32_t retryAfterSeconds,
                    uint32_t configHash, uint16_t sleepMinutes, uint32_t now);

// 1, 2, 10, then 60 minutes.
uint32_t networkRetrySeconds(uint8_t failures);
void recordNetworkFailure(NetworkRetry& r, bool timeValid, uint32_t now);

}  // namespace backoff
