#include "weather/weather.h"
#include <algorithm>
#include "config/validate.h"
#include "net/https.h"
#include "net/http_date.h"
#include "esp_timer.h"
namespace weather {
namespace {
std::string encode(const std::string& input) {
  const char hex[] = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : input) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') out += c;
    else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
  }
  return out;
}
// An unknown or retired area id. d1.weather.com.cn answers it with "302 Found"
// to /other/weather_error_404.html (observed 2026-11-10), not with 404.
bool unknownArea(const HttpResponse& r) {
  return r.status == 404 || (r.status >= 300 && r.status < 400 && r.location.find("404") != std::string::npos);
}
bool usable(const HttpResponse& r, std::string& error) {
  if (!r.transportOk || r.status != 200) { error = "天气服务暂时不可用，请重试"; return false; }
  return true;
}
}
operation::Result locate(Location& out, std::string& error, uint32_t budgetMs, operation::Cancel cancel) {
  const auto r = httpsGet("wgeo.weather.com.cn", "/ip/", budgetMs, cancel);
  if (r.cancelled) return operation::Result::Cancelled;
  if (!usable(r, error) || !parseLocation(r.body, out)) {
    error = "未能自动定位，请搜索城市或区县"; return operation::Result::Failed;
  }
  return operation::Result::Ok;
}
operation::Result search(const std::string& query, std::vector<Location>& out, std::string& error,
                         uint32_t budgetMs, operation::Cancel cancel) {
  if (!validate::location(query)) { error = "请输入城市或区县（最多 64 字节）"; return operation::Result::Failed; }
  const auto r = httpsGet("toy1.weather.com.cn", "/search?cityname=" + encode(query), budgetMs, cancel);
  if (r.cancelled) return operation::Result::Cancelled;
  if (!usable(r, error)) return operation::Result::Failed;
  if (!parseSearch(r.body, out)) { error = "地区数据暂时不可用，请重试"; return operation::Result::Failed; }
  return operation::Result::Ok;
}
Result fetch(const AppConfig& config, uint32_t now, uint32_t budgetMs, operation::Cancel cancel) {
  Result result;
  if (cancel.requested()) { result.cancelled = true; return result; }
  const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(budgetMs) * 1000;
  const auto left = [&]() { return static_cast<uint32_t>(std::max<int64_t>(0, (deadline - esp_timer_get_time()) / 1000)); };
  Location place{config.locationId, config.locationName};
  if (!validAreaId(place.id)) {
    if (config.legacyLocation && !config.locationAuto) {
      std::vector<Location> found;
      const auto searched = search(config.city, found, result.error, left(), cancel);
      if (searched != operation::Result::Ok) { result.cancelled = searched == operation::Result::Cancelled; return result; }
      if (found.size() != 1) { result.needsLocation = true; result.error = "请确认原配置的天气地区"; return result; }
      place = found.front();
    } else if (config.locationAuto) {
      const auto located = locate(place, result.error, left(), cancel);
      if (located != operation::Result::Ok) { result.cancelled = located == operation::Result::Cancelled; return result; }
    } else { result.needsLocation = true; result.error = "请先选择天气地区"; return result; }
  }
  const auto response = httpsGet("d1.weather.com.cn", "/weather_index/" + place.id + ".html", left(), cancel);
  if (response.cancelled) { result.cancelled = true; return result; }
  result.retryAfter = response.retryAfter;
  if (!usable(response, result.error)) {
    if (response.status == 429) result.failure = Failure::RateLimited;
    if (unknownArea(response)) { result.needsLocation = true; result.error = "该地区暂不可用，请重新选择"; }
    return result;
  }
  parseHttpDate(response.date, result.serverTime);
  const uint32_t dateTime = result.serverTime ? result.serverTime : now;
  if (!parseWeather(response.body, localDate(dateTime), result.data)) {
    result.error = "天气数据不完整或已过期，请稍后重试"; return result;
  }
  if (place.name.empty()) place.name = result.data.city;
  result.location = place; result.ok = true; result.failure = Failure::None;
  return result;
}
} // namespace weather
