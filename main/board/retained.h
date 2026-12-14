#pragma once
// State that survives deep sleep (RTC memory), validated by a checksum. It is
// discarded on every other reset, so a power cycle always starts cleanly.
#include <cstdint>

#include "net/wifi.h"
#include "net/clock_drift.h"
#include "net/offline_policy.h"
#include "board/button_logic.h"
#include "weather/backoff.h"
#include "news/news.h"
#include "weather/snapshot.h"

struct RetainedState {
  // Clock
  bool timeValid;          // system time came from NTP / HTTP Date / the phone
  uint32_t lastNtpSync;
  ClockDrift drift;        // learned clock rate, taken off on every wake
  // Schedule
  bool forceWeather;       // fetch weather on the next wake regardless of interval
  uint32_t nextWeather;    // Unix time the next weather fetch is due
  // Settings snapshot for minute wakes (no credentials)
  bool settingsValid;
  uint8_t model, showTime, startHour, endHour;
  uint16_t sleepMinutes;
  uint32_t weatherHash;
  // Retry policies
  NetworkRetry network;
  WeatherBackoff weather;
  WifiHint wifiHint;
  bool portalAttempted;    // automatic portal timed out; wait for button/reset
  offline::State offline;
  bool clockFrameReady;    // progress/setup/sleep pages cannot receive clock partials
  button::Retained button;
  bool setupRequired;     // no usable configuration: wait for a user, no timer
  news::Cache news;        // headline/validators survive deep sleep, not reset
  uint8_t batteryShown;    // battery bars last drawn + 1 (0: none yet)
  uint8_t page;            // Page shown; nextWeather is that page's next refresh
  WeatherSnapshot shown;   // last downloaded weather, for an instant page switch
  int32_t weatherDay;      // local day (days since 1970) of the weather picture on the panel; 0: none
  bool storageNoticeShown; // the "resources damaged" page is on the panel
};

namespace retained {

// Loads the RTC copy when `deepSleepWake` and it is intact; otherwise resets it.
// Returns whether a valid copy was found.
bool load(bool deepSleepWake);
RetainedState& state();
void save();  // recompute the checksum; call before sleeping

}  // namespace retained
