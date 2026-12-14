#pragma once
// Weather content consumed by the screen layouts.
#include <cstdint>
#include <string>

// Icon index for weather that is not known (drawn as nothing).
constexpr int kNoWeatherIcon = -1;

struct DayForecast {
  std::string tempMin, tempMax;   // "16"
  std::string textDay, textNight; // "晴"
  int iconDay = 0, iconNight = 0; // display icon index (see weather::mapIcon)
};

struct WeatherData {
  std::string city;         // resolved city name for display
  std::string date;         // "2026-10-02" (first forecast day)
  std::string dateLine;     // "2026-10-02 周五"
  std::string lunar;        // "丙午年八月廿二"
  std::string message;      // news headline, or forecast summary as fallback
  std::string airQuality = "--";  // category, e.g. "优"
  std::string aqi;
  int nowIcon = 0;
  std::string nowTemp, nowHumidity, nowText;
  DayForecast today, tomorrow;
};
