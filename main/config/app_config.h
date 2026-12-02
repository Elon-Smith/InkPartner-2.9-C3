#pragma once
// Device configuration stored as /config.json on the LittleFS partition.
// Loads legacy v1-v3 settings and writes v4 without provider credentials.
#include <cstdint>
#include <string>
#include <vector>

#include "config/features.h"

// Screen pages, in the order the user enabled them; a short press shows the
// next one. Values are stored in RTC memory and must stay stable.
// 4..7 (2026-12-01) are set on the phone and shown only once filled in.
enum class Page : uint8_t { Weather = 0, Calendar = 1, StockChart = 2, StockList = 3,
                            Countdown = 4, Anniversary = 5, Card = 6, Quote = 7 };
constexpr uint8_t kPageCount = 8;
// Pages earlier firmware understands in "pages"; newer ones go to "page_order".
constexpr uint8_t kLegacyPageCount = 4;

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
  // 2026-12-01 additions (optional objects): content of the phone-set pages.
  CountdownSettings countdown;
  AnniversarySettings anniversary;
  CardSettings card;
  QuoteSettings quote;

  bool weatherReady() const;   // a location can be resolved
  uint32_t weatherHash() const;  // identity of source/mode/area for backoff
};

namespace config {

// Maps "epd2in9d"/"wx29" to the model index; false for any other panel.
bool modelForType(const std::string& type, uint8_t& model);

// "weather,calendar,chart,list,countdown,anniversary,card,quote": 1..8
// distinct known names, order kept.
bool parsePages(const std::string& text, std::vector<uint8_t>& out);
// The same list as saved in /config.json, read leniently: unknown or repeated
// names are skipped and an empty result becomes {Weather}.
void parseSavedPages(const std::string& text, std::vector<uint8_t>& out);
std::string joinPages(const std::vector<uint8_t>& pages);
inline const char* pageName(uint8_t page) {
  static const char* const names[kPageCount] = {"weather", "calendar", "chart", "list",
                                                "countdown", "anniversary", "card", "quote"};
  return page < kPageCount ? names[page] : "";
}
// A page that can be shown: the phone-set pages need their content filled in.
inline bool pageReady(const AppConfig& c, uint8_t page) {
  switch (static_cast<Page>(page)) {
    case Page::Countdown: return c.countdown.ready();
    case Page::Anniversary: return c.anniversary.ready();
    case Page::Card: return c.card.ready();
    case Page::Quote: return c.quote.ready();
    default: return page < kPageCount;
  }
}

// Parses and validates a config.json document.
bool parse(const char* json, size_t length, AppConfig& out);
std::string serialize(const AppConfig& config);

// File operations under `dir` (e.g. "/fs"). Load falls back to config.bak and
// promotes it; save writes config.tmp, verifies it, then swaps it in.
bool load(const char* dir, AppConfig& out);
bool save(const char* dir, const AppConfig& config);

}  // namespace config
