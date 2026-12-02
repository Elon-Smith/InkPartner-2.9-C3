#include "config/app_config.h"

#include <cstdio>
#include <cmath>
#include <climits>
#include <cstring>
#include <memory>

#include "cJSON.h"
#include "config/validate.h"
#include "stock/stock.h"
#include "weather/weather_parse.h"

namespace {

constexpr size_t kMaxConfigBytes = 8192;  // own quote lines can take about 2 KB
constexpr uint8_t kHashSchema = 4;

struct JsonDeleter {
  void operator()(cJSON* item) const { cJSON_Delete(item); }
};
using JsonPtr = std::unique_ptr<cJSON, JsonDeleter>;

bool stringField(const cJSON* root, const char* key, size_t minimum, size_t maximum,
                 std::string& out) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
  if (!cJSON_IsString(item) || item->valuestring == nullptr) return false;
  const size_t length = strlen(item->valuestring);
  if (length < minimum || length > maximum) return false;
  out = item->valuestring;
  return true;
}

std::string optionalString(const cJSON* root, const char* key) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
  return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

// Integer value, or `fallback` when missing / not an integer number.
int intField(const cJSON* root, const char* key, int fallback) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
  if (!cJSON_IsNumber(item)) return fallback;
  const double value = item->valuedouble;
  if (!std::isfinite(value) || value < INT_MIN || value > INT_MAX ||
      value != std::floor(value)) return fallback;
  return static_cast<int>(value);
}

std::string path(const char* dir, const char* name) { return std::string(dir) + "/" + name; }

bool readFile(const std::string& file, std::string& out) {
  FILE* f = fopen(file.c_str(), "rb");
  if (!f) return false;
  std::string buffer(kMaxConfigBytes + 1, ' ');  // heap: the main task stack is 16 KB
  const size_t n = fread(buffer.data(), 1, buffer.size(), f);
  fclose(f);
  if (n == 0 || n > kMaxConfigBytes) return false;
  buffer.resize(n);
  out = std::move(buffer);
  return true;
}

bool exists(const std::string& file) {
  FILE* f = fopen(file.c_str(), "rb");
  if (f) fclose(f);
  return f != nullptr;
}

}  // namespace

bool AppConfig::weatherReady() const {
  return locationAuto || weather::validAreaId(locationId) || (legacyLocation && validate::location(city));
}

uint32_t AppConfig::weatherHash() const {
  const uint8_t separator = 0;
  uint32_t hash = validate::fnv1a(&kHashSchema, 1);
  hash = validate::fnv1a(&locationAuto, sizeof(locationAuto), hash);
  for (const std::string* part : {&locationId, &city}) {
    hash = validate::fnv1a(part->data(), part->size(), hash);
    hash = validate::fnv1a(&separator, 1, hash);
  }
  return hash;
}

namespace config {

bool parsePages(const std::string& text, std::vector<uint8_t>& out) {
  std::vector<uint8_t> pages;
  size_t start = 0;
  if (text.size() > 64) return false;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i < text.size() && text[i] != ',') continue;
    const std::string name = text.substr(start, i - start);
    start = i + 1;
    uint8_t page = kPageCount;
    for (uint8_t p = 0; p < kPageCount; ++p) if (name == pageName(p)) page = p;
    if (page == kPageCount) return false;
    for (uint8_t existing : pages) if (existing == page) return false;
    pages.push_back(page);
  }
  if (pages.empty()) return false;
  out = pages;
  return true;
}

void parseSavedPages(const std::string& text, std::vector<uint8_t>& out) {
  std::vector<uint8_t> pages;
  size_t start = 0;
  const size_t length = text.size() > 512 ? 512 : text.size();
  for (size_t i = 0; i <= length; ++i) {
    if (i < length && text[i] != ',') continue;
    const std::string name = text.substr(start, i - start);
    start = i + 1;
    for (uint8_t p = 0; p < kPageCount; ++p) {
      if (name != pageName(p)) continue;
      bool seen = false;
      for (uint8_t existing : pages) seen = seen || existing == p;
      if (!seen) pages.push_back(p);
    }
  }
  if (pages.empty()) pages.push_back(static_cast<uint8_t>(Page::Weather));
  out = pages;
}

std::string joinPages(const std::vector<uint8_t>& pages) {
  std::string out;
  for (uint8_t p : pages) { if (!out.empty()) out += ','; out += pageName(p); }
  return out;
}

bool modelForType(const std::string& type, uint8_t& model) {
  if (type == "epd2in9d") model = 10;
  else if (type == "wx29") model = 0;
  else return false;
  return true;
}

bool parse(const char* json, size_t length, AppConfig& out) {
  JsonPtr root(cJSON_ParseWithLength(json, length));
  if (!root || !cJSON_IsObject(root.get())) return false;
  const cJSON* doc = root.get();

  AppConfig c;
  std::string password;
  const bool passwordOk = stringField(doc, "wifi_password", 0, 0, password) ||
                          stringField(doc, "wifi_password", 8, 64, password);
  const int showTime = intField(doc, "showtime", -1);
  const int sleepMinutes = intField(doc, "sleeptime", -1);
  const int startHour = intField(doc, "start_time", -1);
  const int endHour = intField(doc, "end_time", -1);
  const int contrast = intField(doc, "contrast", -1);
  const int version = intField(doc, "config_version", 1);
  c.city = validate::trim(optionalString(doc, "city"));
  c.epdType = optionalString(doc, "epd_type");
  if (!stringField(doc, "wifi_ssid", 1, 32, c.wifiSsid) || !passwordOk ||
      !modelForType(c.epdType, c.epdModel) ||
      (showTime != 0 && showTime != 1) || sleepMinutes < 30 || sleepMinutes > 240 ||
      sleepMinutes % 30 != 0 || startHour < 0 || startHour > 23 || endHour <= startHour ||
      endHour > 24 || contrast < 0 || contrast > 255)
    return false;
  c.wifiPassword = password;
  c.showTime = static_cast<uint8_t>(showTime);
  c.sleepMinutes = static_cast<uint16_t>(sleepMinutes);
  c.startHour = static_cast<uint8_t>(startHour);
  c.endHour = static_cast<uint8_t>(endHour);
  c.contrast = static_cast<uint8_t>(contrast);
  if (version < 1 || version > 4) return false;
  if (version < 4) {
    c.locationId = optionalString(doc, "qweather_location_id");
    c.locationName = optionalString(doc, "qweather_location_name");
    if (!weather::validAreaId(c.locationId)) c.locationId.clear();
    if (c.locationId.empty() && weather::validAreaId(c.city)) c.locationId = c.city;
    c.locationAuto = false;
    c.legacyLocation = true;
    if (!validate::location(c.city) && c.locationId.empty()) return false;
  } else {
    const cJSON* automatic = cJSON_GetObjectItemCaseSensitive(doc, "location_auto");
    if (!cJSON_IsBool(automatic)) return false;
    c.locationAuto = cJSON_IsTrue(automatic);
    c.locationId = optionalString(doc, "location_id");
    c.locationName = optionalString(doc, "location_name");
    if (!c.locationId.empty() && !weather::validAreaId(c.locationId)) return false;
    if (!c.locationAuto && !weather::validAreaId(c.locationId)) return false;
  }
  if (c.locationName.size() > 96) return false;
  const cJSON* pages = cJSON_GetObjectItemCaseSensitive(doc, "pages");
  // A saved page list never invalidates the whole file (that would reopen
  // setup): unknown or repeated names are skipped, nothing valid = weather.
  // "page_order" (2026-12-01) holds every page; "pages" only the legacy ones.
  const cJSON* order = cJSON_GetObjectItemCaseSensitive(doc, "page_order");
  if (order && cJSON_IsString(order)) parseSavedPages(order->valuestring, c.pages);
  else if (pages && cJSON_IsString(pages)) parseSavedPages(pages->valuestring, c.pages);
  // Phone-set page content: a section that does not validate is dropped alone.
  std::string ignored;
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "countdown"))
    if (!features::parseCountdown(s, c.countdown, ignored)) c.countdown = {};
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "anniversary"))
    if (!features::parseAnniversary(s, c.anniversary, ignored)) c.anniversary = {};
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "card"))
    if (!features::parseCard(s, c.card, ignored)) c.card = {};
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "quote"))
    if (!features::parseQuote(s, c.quote, ignored)) c.quote = {};
  const cJSON* stocks = cJSON_GetObjectItemCaseSensitive(doc, "stocks");
  if (stocks && (!cJSON_IsString(stocks) || !stock::parseCodes(stocks->valuestring, c.stocks))) return false;
  out = c;
  return true;
}

std::string serialize(const AppConfig& c) {
  JsonPtr root(cJSON_CreateObject());
  cJSON* doc = root.get();
  cJSON_AddNumberToObject(doc, "config_version", 4);
  cJSON_AddStringToObject(doc, "city", c.city.c_str());
  cJSON_AddStringToObject(doc, "epd_type", c.epdType.c_str());
  cJSON_AddNumberToObject(doc, "epd_type_index", c.epdModel);
  cJSON_AddNumberToObject(doc, "showtime", c.showTime);
  cJSON_AddNumberToObject(doc, "sleeptime", c.sleepMinutes);
  cJSON_AddNumberToObject(doc, "start_time", c.startHour);
  cJSON_AddNumberToObject(doc, "end_time", c.endHour);
  cJSON_AddStringToObject(doc, "update_time", c.startHour == 0 && c.endHour == 24 ? "1" : "2");
  cJSON_AddStringToObject(doc, "wifi_ssid", c.wifiSsid.c_str());
  cJSON_AddStringToObject(doc, "wifi_password", c.wifiPassword.c_str());
  cJSON_AddNumberToObject(doc, "contrast", c.contrast);
  cJSON_AddBoolToObject(doc, "location_auto", c.locationAuto);
  cJSON_AddStringToObject(doc, "location_id", c.locationId.c_str());
  cJSON_AddStringToObject(doc, "location_name", c.locationName.c_str());
  // Earlier firmware (for example a restored factory program) rejects unknown
  // names in "pages", so it only gets the legacy ones; "page_order" has all.
  std::vector<uint8_t> legacy;
  for (uint8_t p : c.pages) if (p < kLegacyPageCount) legacy.push_back(p);
  if (legacy.empty()) legacy.push_back(static_cast<uint8_t>(Page::Weather));
  cJSON_AddStringToObject(doc, "pages", joinPages(legacy).c_str());
  cJSON_AddStringToObject(doc, "page_order", joinPages(c.pages).c_str());
  cJSON_AddStringToObject(doc, "stocks", stock::joinCodes(c.stocks).c_str());
  cJSON_AddItemToObject(doc, "countdown", features::toJson(c.countdown));
  cJSON_AddItemToObject(doc, "anniversary", features::toJson(c.anniversary));
  cJSON_AddItemToObject(doc, "card", features::toJson(c.card));
  cJSON_AddItemToObject(doc, "quote", features::toJson(c.quote));
  char* text = cJSON_PrintUnformatted(doc);
  std::string result = text ? text : "";
  cJSON_free(text);
  return result;
}

bool load(const char* dir, AppConfig& out) {
  std::string text;
  const std::string primary = path(dir, "config.json"), backup = path(dir, "config.bak");
  if (readFile(primary, text) && parse(text.data(), text.size(), out)) return true;
  if (!readFile(backup, text) || !parse(text.data(), text.size(), out)) return false;
  remove(primary.c_str());
  rename(backup.c_str(), primary.c_str());  // best effort; the parsed copy is valid
  return true;
}

bool save(const char* dir, const AppConfig& config) {
  const std::string text = serialize(config);
  if (text.empty() || text.size() > kMaxConfigBytes) return false;
  const std::string tmp = path(dir, "config.tmp"), primary = path(dir, "config.json"),
                    backup = path(dir, "config.bak");
  remove(tmp.c_str());
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  const bool written = fwrite(text.data(), 1, text.size(), f) == text.size();
  const bool closed = fclose(f) == 0;
  std::string verify;
  AppConfig check;
  if (!written || !closed || !readFile(tmp, verify) || verify != text ||
      !parse(verify.data(), verify.size(), check)) {
    remove(tmp.c_str());
    return false;
  }
  const bool hadPrimary = exists(primary);
  remove(backup.c_str());
  if (hadPrimary && rename(primary.c_str(), backup.c_str()) != 0) {
    remove(tmp.c_str());
    return false;
  }
  if (rename(tmp.c_str(), primary.c_str()) == 0) {
    remove(backup.c_str());
    return true;
  }
  if (hadPrimary) rename(backup.c_str(), primary.c_str());
  remove(tmp.c_str());
  return false;
}

}  // namespace config
