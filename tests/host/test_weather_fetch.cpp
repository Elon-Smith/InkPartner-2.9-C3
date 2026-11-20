// Real weather.cpp request chain with a fake HTTPS transport: how responses
// of d1.weather.com.cn are classified. From the 2026-11-10 secondary audit
// (F1): an unknown area id answers "302 Found" to
// /other/weather_error_404.html, not 404.
#include "check.h"
#include "net/https.h"
#include "weather/weather.h"
#include <map>

namespace fetchfake {
std::map<std::string, HttpResponse> replies;
HttpResponse reply(int status, const char* location = "", bool transport = true) {
  HttpResponse r; r.transportOk = transport; r.status = transport ? status : 0;
  r.body = transport ? "<html></html>" : ""; r.location = location; return r;
}
}
int64_t esp_timer_get_time() { return 0; }
HttpResponse httpsGet(const std::string& host, const std::string& path, uint32_t, operation::Cancel) {
  auto it = fetchfake::replies.find(host + path);
  return it == fetchfake::replies.end() ? HttpResponse{} : it->second;
}

static weather::Result fetchWith(const HttpResponse& r) {
  fetchfake::replies.clear();
  fetchfake::replies["d1.weather.com.cn/weather_index/101999999.html"] = r;
  AppConfig c; c.wifiSsid = "Home"; c.locationAuto = false; c.locationId = "101999999"; c.locationName = "x";
  return weather::fetch(c, 1794283200, 22000, {});
}

TEST(weather_unknown_area_redirect_or_404_requests_new_location) {
  auto r = fetchWith(fetchfake::reply(302, "http://www.weather.com.cn/other/weather_error_404.html?r=d1"));
  CHECK(!r.ok && r.needsLocation && r.error == "该地区暂不可用，请重新选择");
  r = fetchWith(fetchfake::reply(404));
  CHECK(!r.ok && r.needsLocation);
}

TEST(weather_other_failures_stay_transient_or_rate_limited) {
  auto r = fetchWith(fetchfake::reply(302, "https://d1.weather.com.cn/weather_index/101999999.html"));
  CHECK(!r.ok && !r.needsLocation && r.failure == weather::Failure::Transient);  // not the 404 page
  r = fetchWith(fetchfake::reply(503));
  CHECK(!r.ok && !r.needsLocation && r.failure == weather::Failure::Transient);
  r = fetchWith(fetchfake::reply(0, "", false));  // DNS / TLS / connection failure
  CHECK(!r.ok && !r.needsLocation && r.failure == weather::Failure::Transient);
  r = fetchWith(fetchfake::reply(429));
  CHECK(!r.ok && !r.needsLocation && r.failure == weather::Failure::RateLimited);
}
