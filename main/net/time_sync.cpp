#include "net/time_sync.h"

#include <sys/time.h>

#include <cstdlib>
#include <ctime>
#include <algorithm>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "sdkconfig.h"
#include "esp_timer.h"

namespace timesync {

void applyTimezone() {
  setenv("TZ", CONFIG_WEATHER_TIMEZONE, 1);
  tzset();
}

uint32_t now() { return static_cast<uint32_t>(time(nullptr)); }

void set(uint32_t unixTime) {
  timeval tv{};
  tv.tv_sec = static_cast<decltype(tv.tv_sec)>(unixTime);
  settimeofday(&tv, nullptr);
}

operation::Result syncNtp(uint32_t timeoutMs, operation::Cancel cancel) {
  using operation::Result;
  if (cancel.requested()) return Result::Cancelled;
  esp_sntp_config_t config =
      ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(2, ESP_SNTP_SERVER_LIST("ntp.aliyun.com", "cn.pool.ntp.org"));
  if (esp_netif_sntp_init(&config) != ESP_OK) return Result::Failed;
  const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(timeoutMs) * 1000;
  bool ok = false;
  while (!cancel.requested() && esp_timer_get_time() < deadline) {
    if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(50)) == ESP_OK) { ok = true; break; }
  }
  esp_netif_sntp_deinit();
  ESP_LOGI("time", "NTP %s", ok ? "synchronized" : "failed");
  return cancel.requested() ? Result::Cancelled : ok ? Result::Ok : Result::Failed;
}

LocalTime local(uint32_t unixTime) {
  const time_t t = static_cast<time_t>(unixTime);
  tm parts;
  localtime_r(&t, &parts);
  return {parts.tm_hour, parts.tm_min, parts.tm_sec};
}

}  // namespace timesync
