#pragma once
// System clock helpers. The ESP32-C3 RTC keeps the system time across deep
// sleep; whether it is trustworthy is tracked in RetainedState.
#include <cstdint>
#include "net/cancel.h"

namespace timesync {

void applyTimezone();  // CONFIG_WEATHER_TIMEZONE, e.g. "CST-8"
uint32_t now();        // Unix seconds
void set(uint32_t unixTime);
int64_t nowUs();             // Unix microseconds
void shiftUs(int64_t delta); // moves the clock by delta microseconds
// SNTP against ntp.aliyun.com / cn.pool.ntp.org (needs a station link).
operation::Result syncNtp(uint32_t timeoutMs, operation::Cancel cancel = {});
// After a successful syncNtp: how far the clock was ahead of NTP (device
// minus NTP, microseconds). Meaningful only if the clock was trusted before.
int64_t lastStepUs();

struct LocalTime {
  int hour, minute, second;
};
LocalTime local(uint32_t unixTime);

}  // namespace timesync
