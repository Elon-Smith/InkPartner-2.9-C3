#include "portal/portal.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include "cJSON.h"
#include "config/features.h"
#include "config/validate.h"
#include "stock/stock.h"
#include "weather/weather_parse.h"
namespace portal {
namespace {
struct Delete { void operator()(cJSON* p) const { cJSON_Delete(p); } };
bool value(const cJSON* doc, const char* name, std::string& out) {
  const cJSON* p = cJSON_GetObjectItemCaseSensitive(doc, name);
  if (!p) return true;
  if (!cJSON_IsString(p) || !p->valuestring) return false;
  out = p->valuestring; return true;
}
bool number(const cJSON* doc, const char* name, int& out, int low, int high) {
  const cJSON* p = cJSON_GetObjectItemCaseSensitive(doc, name);
  if (!p) return true;
  if (!cJSON_IsNumber(p) || !std::isfinite(p->valuedouble) || p->valuedouble < low ||
      p->valuedouble > high || std::floor(p->valuedouble) != p->valuedouble) return false;
  out = static_cast<int>(p->valuedouble); return true;
}
}
bool applyPatch(const std::string& json, Draft& draft, std::string& error) {
  error = "设置格式不正确，请检查后重试";
  if (json.size() > kMaxPatchBytes || json.find("\\u0000") != std::string::npos) return false;
  std::unique_ptr<cJSON, Delete> root(cJSON_ParseWithLength(json.c_str(), json.size() + 1));
  if (!cJSON_IsObject(root.get())) return false;
  const cJSON* doc = root.get();
  // Reject unknown / duplicate keys, including obsolete provider credentials.
  const cJSON* item = nullptr;
  cJSON_ArrayForEach(item, doc) {
    bool known = false;
    for (const char* name : {"wifi_ssid", "password", "open_network", "invalidate_network", "location_auto", "location_id", "location_name",
                             "screen", "showtime", "interval_minutes", "start", "end", "pages", "stocks",
                             "countdown", "anniversary", "card", "quote"})
      if (item->string && !strcmp(name, item->string)) known = true;
    if (!known) return false;
    for (const cJSON* prior = doc->child; prior != item; prior = prior->next)
      if (!strcmp(prior->string, item->string)) return false;
  }
  AppConfig next = draft.config;
  bool nextOpen = draft.openNetwork;
  std::string password;
  if (!value(doc, "wifi_ssid", next.wifiSsid) || !value(doc, "password", password) ||
      !value(doc, "location_id", next.locationId) || !value(doc, "location_name", next.locationName) ||
      !value(doc, "screen", next.epdType)) return false;
  const cJSON* open = cJSON_GetObjectItemCaseSensitive(doc, "open_network");
  if (open && !cJSON_IsBool(open)) return false;
  const bool networkEdit = cJSON_HasObjectItem(doc, "wifi_ssid") || cJSON_HasObjectItem(doc, "password") || open;
  if (networkEdit) {
    if (open) nextOpen = cJSON_IsTrue(open);
    else if (!password.empty()) nextOpen = false;
    else if (next.wifiSsid != draft.config.wifiSsid)
      nextOpen = next.wifiSsid == draft.savedConfig.wifiSsid && draft.savedConfig.wifiPassword.empty();
    if (next.wifiSsid.empty() || next.wifiSsid.size() > 32) { error = "请选择 Wi-Fi，名称最多 32 字节"; return false; }
    if (cJSON_IsTrue(open)) next.wifiPassword.clear();
    else if (!password.empty()) next.wifiPassword = password;
    else if (next.wifiSsid != draft.config.wifiSsid)
      next.wifiPassword = next.wifiSsid == draft.savedConfig.wifiSsid ? draft.savedConfig.wifiPassword : "";
    if (!next.wifiPassword.empty() && (next.wifiPassword.size() < 8 || next.wifiPassword.size() > 64)) {
      error = "Wi-Fi 密码应为 8～64 字节"; return false;
    }
  }
  const cJSON* automatic = cJSON_GetObjectItemCaseSensitive(doc, "location_auto");
  if (automatic) {
    if (!cJSON_IsBool(automatic)) return false;
    next.locationAuto = cJSON_IsTrue(automatic);
  }
  const bool locationEdit = automatic || cJSON_HasObjectItem(doc, "location_id") || cJSON_HasObjectItem(doc, "location_name");
  if (locationEdit) {
    if (next.locationAuto && automatic) { next.locationId.clear(); next.locationName.clear(); }
    if ((!next.locationAuto || !next.locationId.empty()) && !weather::validAreaId(next.locationId)) {
      error = "请从搜索结果中选择天气地区"; return false;
    }
    if (next.locationName.size() > 96) return false;
    next.city.clear(); next.legacyLocation = false;
  }
  std::string pages, stocks;
  if (!value(doc, "pages", pages) || !value(doc, "stocks", stocks)) return false;
  if (cJSON_HasObjectItem(doc, "pages") && !config::parsePages(pages, next.pages)) {
    error = "请至少选择一个显示页面"; return false;
  }
  if (cJSON_HasObjectItem(doc, "stocks") && !stock::parseCodes(stocks, next.stocks)) {
    error = "股票代码格式如 sh600519、sz000001，最多 5 个"; return false;
  }
  // Content of the phone-set pages; each section is validated as a whole.
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "countdown"))
    if (!features::parseCountdown(s, next.countdown, error)) return false;
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "anniversary")) {
    if (!features::parseAnniversary(s, next.anniversary, error)) return false;
    next.anniversary.photo = draft.config.anniversary.photo;  // only the photo endpoints change it
  }
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "card"))
    if (!features::parseCard(s, next.card, error)) return false;
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "quote"))
    if (!features::parseQuote(s, next.quote, error)) return false;
  int show = next.showTime, interval = next.sleepMinutes, start = next.startHour, end = next.endHour;
  if (!number(doc, "showtime", show, 0, 1) || !number(doc, "interval_minutes", interval, 30, 240) ||
      !number(doc, "start", start, 0, 23) || !number(doc, "end", end, 1, 24) || end <= start || interval % 30) {
    error = "请检查更新频率和时段，结束时间必须晚于开始时间"; return false;
  }
  if (!config::modelForType(next.epdType, next.epdModel)) { error = "未知屏幕类型"; return false; }
  next.showTime = show; next.sleepMinutes = interval; next.startHour = start; next.endHour = end;
  const cJSON* invalidate = cJSON_GetObjectItemCaseSensitive(doc, "invalidate_network");
  if (invalidate && !cJSON_IsBool(invalidate)) return false;
  if (next.wifiSsid != draft.config.wifiSsid || next.wifiPassword != draft.config.wifiPassword || nextOpen != draft.openNetwork) {
    draft.wifiReady = false; draft.weatherReady = false;
    if (next.locationAuto) { next.locationId.clear(); next.locationName.clear(); }
  }
  if (cJSON_IsTrue(invalidate)) { draft.wifiReady = false; draft.weatherReady = false; }
  if (locationEdit) draft.weatherReady = false;
  if (!draft.weatherReady) draft.weather = WeatherData{};
  draft.config = next; draft.openNetwork = nextOpen; ++draft.revision; error.clear(); return true;
}
bool canFinish(const Draft& draft) {
  return draft.wifiReady && draft.weatherReady && weather::validAreaId(draft.config.locationId) && !draft.config.wifiSsid.empty();
}
namespace {
// Replaces (or removes) <dir>/photo.bin: written to photo.tmp, read back, renamed.
bool savePhoto(const char* dir, const std::string& photo) {
  const std::string file = std::string(dir) + "/" + features::kPhotoFile, tmp = std::string(dir) + "/photo.tmp";
  if (photo.empty()) { remove(file.c_str()); return true; }
  if (photo.size() != features::kPhotoBytes) return false;
  remove(tmp.c_str());
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  const bool written = fwrite(photo.data(), 1, photo.size(), f) == photo.size();
  const bool closed = fclose(f) == 0;
  std::string check(photo.size(), ' ');
  f = written && closed ? fopen(tmp.c_str(), "rb") : nullptr;
  const bool same = f && fread(check.data(), 1, check.size(), f) == check.size() && check == photo;
  if (f) fclose(f);
  if (!same) { remove(tmp.c_str()); return false; }
  remove(file.c_str());
  if (rename(tmp.c_str(), file.c_str()) != 0) { remove(tmp.c_str()); return false; }
  return true;
}
}  // namespace

bool commit(const char* dir, const Draft& draft, AppConfig& saved, std::string& error) {
  if (!canFinish(draft)) { error = "请先验证 Wi-Fi 和天气"; return false; }
  if (draft.photoChanged && !savePhoto(dir, draft.photo)) { error = "照片保存失败，请重试；原设置未被替换"; return false; }
  if (!config::save(dir, draft.config)) { error = "保存失败，请重试；原设置未被替换"; return false; }
  saved = draft.config; error.clear(); return true;
}
} // namespace portal
