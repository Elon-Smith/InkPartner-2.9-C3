#pragma once
// Device configuration stored as /config.json on the LittleFS partition.
// Loads legacy v1-v3 settings and writes v4 without provider credentials.
#include <cstdint>
#include <string>
#include <vector>

// Screen pages, in the order the user enabled them; a short press shows the
// next one. Values are stored in RTC memory and must stay stable.
enum class Page : uint8_t { Weather = 0, Calendar = 1, StockChart = 2, StockList = 3 };
constexpr uint8_t kPageCount = 4;

struct AppConfig {
  std::string wifiSsid;
  std::string wifiPassword;
  std::string city;          // legacy city query, or resolved display city
  std::string epdType = "epd2in9d";
  uint8_t epdModel = 10;     // epd::Model value derived from epdType
  uint8_t showTime = 1;      // 1: clock + weather, 0: weather only
  uint16_t sleepMinutes = 60;  // weather update interval: 30..240, multiple of 30
  uint8_t startHour = 0;     // weather updates only in [startHour, endHour)
  uint8_t endHour = 24;
  uint8_t contrast = 0;      // kept for compatibility; unused by the 2.9" panels
  // v4: weather.com.cn area; legacy city is resolved once during migration.
  bool locationAuto = true;
  bool legacyLocation = false;
  std::string locationId;
  std::string locationName;
  // v4 additions (optional keys): enabled pages and stock codes.
  std::vector<uint8_t> pages{static_cast<uint8_t>(Page::Weather)};
  std::vector<std::string> stocks{"sh000001"};

  bool weatherReady() const;   // a location can be resolved
  uint32_t weatherHash() const;  // identity of source/mode/area for backoff
};

namespace config {

// Maps "epd2in9d"/"wx29" to the model index; false for any other panel.
bool modelForType(const std::string& type, uint8_t& model);

// "weather,calendar,chart,list": 1..4 distinct known names, order kept.
bool parsePages(const std::string& text, std::vector<uint8_t>& out);
std::string joinPages(const std::vector<uint8_t>& pages);
const char* pageName(uint8_t page);

// Parses and validates a config.json document.
bool parse(const char* json, size_t length, AppConfig& out);
std::string serialize(const AppConfig& config);

// File operations under `dir` (e.g. "/fs"). Load falls back to config.bak and
// promotes it; save writes config.tmp, verifies it, then swaps it in.
bool load(const char* dir, AppConfig& out);
bool save(const char* dir, const AppConfig& config);

}  // namespace config
