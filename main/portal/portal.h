#pragma once
#include <cstdint>
#include <string>
#include "config/app_config.h"
#include "weather/weather_data.h"
#include "net/cancel.h"
namespace portal {
struct Draft {
  AppConfig config;
  AppConfig savedConfig;  // original credentials, never exposed through HTTP
  bool openNetwork = false;  // independent of an as-yet empty password draft
  bool wifiReady = false, weatherReady = false;
  uint32_t revision = 0;
  WeatherData weather;
};
// JSON patch; atomic validation, secret retention, verification invalidation.
bool applyPatch(const std::string& json, Draft& draft, std::string& error);
bool canFinish(const Draft& draft);
bool commit(const char* dir, const Draft& draft, AppConfig& saved, std::string& error);
using Complete = void (*)(const AppConfig&, const WeatherData&);
using Ready = void (*)();
enum class Exit { Saved, Cancelled, Timeout, Error };
// Complete runs on the main task after the HTTP response, before AP shutdown.
Exit run(AppConfig& config, bool haveConfig, const char* configDir, uint32_t timeoutMs, Complete complete,
         Ready ready = nullptr, operation::Cancel cancel = {});
} // namespace portal
