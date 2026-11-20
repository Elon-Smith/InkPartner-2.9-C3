#pragma once
#include "config/app_config.h"
#include "net/cancel.h"
#include "weather/weather_parse.h"

namespace weather {
struct Result {
  bool ok = false;
  bool cancelled = false;
  bool needsLocation = false;
  WeatherData data;
  Location location;
  Failure failure = Failure::Transient;
  uint32_t retryAfter = 0;
  uint32_t serverTime = 0;
  std::string error;
};
operation::Result locate(Location& out, std::string& error, uint32_t budgetMs = 12000,
                         operation::Cancel cancel = {});
operation::Result search(const std::string& query, std::vector<Location>& out, std::string& error,
                         uint32_t budgetMs = 12000, operation::Cancel cancel = {});
Result fetch(const AppConfig& config, uint32_t now, uint32_t budgetMs = 22000,
             operation::Cancel cancel = {});
}  // namespace weather
