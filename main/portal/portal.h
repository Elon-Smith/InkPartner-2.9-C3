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
  // Anniversary photo (features::kPhotoBytes, 1 bpp) uploaded from the phone;
  // written to <dir>/photo.bin only by commit().
  std::string photo;
  bool photoChanged = false;
};
// JSON patch; atomic validation, secret retention, verification invalidation.
bool applyPatch(const std::string& json, Draft& draft, std::string& error);
bool canFinish(const Draft& draft);
bool commit(const char* dir, const Draft& draft, AppConfig& saved, std::string& error);
// Largest JSON body accepted from the setup page (own quote lines take ~2 KB).
constexpr size_t kMaxPatchBytes = 6144;
using Complete = void (*)(const AppConfig&, const WeatherData&);
using Ready = void (*)();
enum class Exit { Saved, Cancelled, Timeout, Error };
// A setup that no phone joins within this time (from when the setup screen is
// shown) closes like a timeout: a press in a bag or box keeps the radio on for
// minutes, not for the whole window. ui::drawPortal tells the user this time.
constexpr uint32_t kJoinWindowMs = 5 * 60 * 1000;
// Complete runs on the main task after the HTTP response, before AP shutdown.
Exit run(AppConfig& config, bool haveConfig, const char* configDir, uint32_t timeoutMs, Complete complete,
         Ready ready = nullptr, operation::Cancel cancel = {});
} // namespace portal
