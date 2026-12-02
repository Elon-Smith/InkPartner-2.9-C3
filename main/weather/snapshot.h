#pragma once
// The weather last shown, kept in RTC memory (deep sleep) so a short press
// that switches back to the weather page can redraw it at once instead of
// waiting for Wi-Fi and a new download. Plain data, fixed size.
#include <cstdint>
#include <string>

#include "weather/weather_data.h"

struct WeatherSnapshot {
  struct Day {
    char tempMin[6], tempMax[6], textDay[28], textNight[28];
    int16_t iconDay, iconNight;
  };
  uint8_t valid;
  uint32_t fetchedAt;  // Unix time of the download
  uint32_t hash;       // weather source/area identity (AppConfig::weatherHash)
  char city[28], date[12], dateLine[24], lunar[32], message[112], airQuality[16], aqi[8];
  char nowTemp[8], nowHumidity[8], nowText[28];
  int16_t nowIcon;
  Day today, tomorrow;
};

namespace snapshot {

void store(WeatherSnapshot& out, const WeatherData& data, uint32_t fetchedAt, uint32_t hash);
bool load(const WeatherSnapshot& in, WeatherData& out);
// Usable for `now`: same area, same local day (`isoToday`), downloaded less
// than `maxAgeMinutes` ago (the weather update interval).
bool fresh(const WeatherSnapshot& s, uint32_t now, uint32_t hash, uint16_t maxAgeMinutes, const std::string& isoToday);

}  // namespace snapshot
