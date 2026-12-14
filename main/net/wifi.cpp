#include "board/trace.h"
#include "net/wifi.h"
#include "net/station_attempt.h"

#include <cstring>
#include <algorithm>
#include <atomic>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include <cstdio>
#include "esp_mac.h"

#include "config/validate.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#if CONFIG_WEATHER_BENCH_OFFLINE
#include "board/retained.h"
#endif

namespace wifi {
namespace {

const char* const TAG = "wifi";
constexpr uint32_t kHintMagic = 0x57464331;  // "WFC1"
constexpr uint32_t kTotalMs = 10000;
bool initialized = false;
bool started = false;
bool portalActive = false;
// Set from the event task when a phone associates with the setup AP. Without
// the event (registration failed) every AP counts as joined, so setup keeps
// its full window instead of closing early.
std::atomic<bool> apJoined{false};
bool joinWatched = false;
Failure failure = Failure::None;
esp_netif_t* staNetif = nullptr;
esp_netif_t* apNetif = nullptr;

uint32_t hintChecksum(const WifiHint& hint) {
  return validate::fnv1a(&hint, offsetof(WifiHint, checksum));
}

bool initOnce() {
  if (initialized) return true;
  // NVS holds only the PHY calibration and the AP hint. It is never erased
  // here: a failure just disables those optional caches.
  const bool nvsOk = nvs_flash_init() == ESP_OK;
  if (!nvsOk) ESP_LOGW(TAG, "NVS unavailable; continuing without it");
  if (esp_netif_init() != ESP_OK) return false;
  const auto loop = esp_event_loop_create_default();
  if (loop != ESP_OK && loop != ESP_ERR_INVALID_STATE) return false;
  if (!staNetif) staNetif = esp_netif_create_default_wifi_sta();
  if (!apNetif) apNetif = esp_netif_create_default_wifi_ap();
  if (!staNetif || !apNetif) return false;
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  cfg.nvs_enable = nvsOk ? 1 : 0;
  if (esp_wifi_init(&cfg) != ESP_OK) return false;
  if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK) { esp_wifi_deinit(); return false; }
  // IDF defaults to world-safe "01" (channels 1-11 only). Chinese routers
  // often auto-select channel 12/13: such networks were invisible to the
  // setup scan and to the missing-SSID scan (falsely counted as missing).
  // CN allows 1-13; 802.11d still follows the connected AP's country IE.
  if (esp_wifi_set_country_code("CN", true) != ESP_OK) ESP_LOGW(TAG, "country code CN not applied");
  joinWatched = esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED,
      [](void*, esp_event_base_t, int32_t, void*) { apJoined = true; }, nullptr, nullptr) == ESP_OK;
  if (!joinWatched) ESP_LOGW(TAG, "AP join events unavailable; setup keeps its full window");
  initialized = true;
  return true;
}

bool loadNvsHint(WifiHint& hint) {
  nvs_handle_t h;
  if (nvs_open("weather-net", NVS_READONLY, &h) != ESP_OK) return false;
  size_t size = sizeof(hint);
  const bool ok = nvs_get_blob(h, "ap", &hint, &size) == ESP_OK && size == sizeof(hint);
  nvs_close(h);
  return ok;
}

void saveNvsHint(const WifiHint* hint) {
  WifiHint old;
  if (hint && loadNvsHint(old) && memcmp(&old, hint, sizeof(old)) == 0) return;  // unchanged
  nvs_handle_t h;
  if (nvs_open("weather-net", NVS_READWRITE, &h) != ESP_OK) return;
  if (hint) nvs_set_blob(h, "ap", hint, sizeof(*hint));
  else nvs_erase_key(h, "ap");
  nvs_commit(h);
  nvs_close(h);
}

uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }


}  // namespace

#if CONFIG_WEATHER_BENCH_OFFLINE
// Bench builds only (tools/build.ps1 -Bench offline / offline-now, see
// Kconfig): the saved network goes "missing". The station then looks for a
// name that is not on the air, through the same radio and scan path as a
// router that is switched off.
const char* const kBenchAbsentSsid = "IP29-BENCH-ABSENT";
static bool benchNetworkMissing() {
  const RetainedState& s = retained::state();
#if CONFIG_WEATHER_BENCH_OFFLINE_NOW
  // As soon as one weather download is on the panel.
  return s.timeValid && s.shown.fetchedAt != 0;
#else
  // Once the clock is set, except while the first clock rate is measured
  // (an NTP anchor, nothing learned yet): one overnight run then shows
  // offline running and the drift compensation together.
  const bool measuring = s.drift.anchorUnix != 0 && s.drift.samples == 0;
  return s.timeValid && !measuring;
#endif
}
#endif

bool hintValid(const WifiHint& hint, const std::string& ssid) {
  if (hint.magic != kHintMagic || hint.ssidHash != validate::fnv1a(ssid.data(), ssid.size()) ||
      hint.channel < 1 || hint.channel > 14 || hint.checksum != hintChecksum(hint))
    return false;
  bool zero = true, ones = true;
  for (uint8_t b : hint.bssid) {
    zero = zero && b == 0;
    ones = ones && b == 0xff;
  }
  return !zero && !ones;
}

ConnectResult connect(const std::string& saved, const std::string& password, WifiHint& hint, operation::Cancel cancel) {
  if (cancel.requested()) return {ConnectStatus::Cancelled};
#if CONFIG_WEATHER_BENCH_OFFLINE
  const std::string ssid = !portalActive && benchNetworkMissing() ? kBenchAbsentSsid : saved;
#else
  const std::string& ssid = saved;
#endif
  const uint32_t startedMs = nowMs();
  if (!initOnce()) { failure = Failure::Internal; return {}; }
  trace::radioOn();
  if (!hintValid(hint, ssid) && !(loadNvsHint(hint) && hintValid(hint, ssid))) hint = WifiHint{};
  const auto result = stationAttempt(ssid, password, hint, portalActive, started, startedMs + kTotalMs, cancel);
  if (result.status == ConnectStatus::Cancelled) {
    esp_wifi_disconnect();
    return result;  // cancellation neither invalidates the hint nor writes NVS
  }
  switch (result.status) {
    case ConnectStatus::Connected: failure = Failure::None; trace::connected(); break;
    case ConnectStatus::NetworkNotFound: failure = Failure::NotFound; break;
    case ConnectStatus::AuthFailed: failure = Failure::Authentication; break;
    case ConnectStatus::DriverError: failure = Failure::Internal; break;
    default: failure = Failure::Timeout; break;
  }
  wifi_ap_record_t ap{};
  if (result.connected() && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
    WifiHint next{};
    next.magic = kHintMagic;
    next.ssidHash = validate::fnv1a(ssid.data(), ssid.size());
    next.channel = ap.primary;
    memcpy(next.bssid, ap.bssid, sizeof(next.bssid));
    next.checksum = hintChecksum(next);
    hint = next;
    if (!portalActive) saveNvsHint(&hint);
  } else if (!result.connected()) {
    // Stop a timed-out association/DHCP attempt, keeping the setup AP alive.
    esp_wifi_disconnect();
    hint = WifiHint{};
    if (!portalActive) saveNvsHint(nullptr);
    ESP_LOGW(TAG, "connection failed class=%u stage=%u reason=%u after %lums",
      unsigned(result.status), unsigned(result.stage), result.reason, (unsigned long)(nowMs() - startedMs));
  }
  return result;
}

bool startAccessPoint() {
  if (!initOnce()) return false;
  wifi_config_t config = {};
  const std::string ssid = hotspotName();
  const char* name = ssid.c_str();
  strncpy(reinterpret_cast<char*>(config.ap.ssid), name, sizeof(config.ap.ssid));
  config.ap.ssid_len = static_cast<uint8_t>(strlen(name));
  config.ap.channel = 11;
  config.ap.authmode = WIFI_AUTH_OPEN;
  config.ap.max_connection = 4;
  apJoined = false;
  if (started) {
    esp_wifi_stop();
    started = false;
  }
  if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK || esp_wifi_set_config(WIFI_IF_AP, &config) != ESP_OK ||
      esp_wifi_start() != ESP_OK)
    return false;
  started = true;
  portalActive = true;
  esp_netif_dns_info_t dns{};
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(192, 168, 4, 1);
  uint8_t offerDns = 2;
  esp_netif_dhcps_stop(apNetif);
  esp_netif_dhcps_option(apNetif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offerDns, sizeof(offerDns));
  esp_netif_set_dns_info(apNetif, ESP_NETIF_DNS_MAIN, &dns);
  esp_netif_dhcps_start(apNetif);
  return true;
}

bool accessPointJoined() { return !joinWatched || apJoined; }
Failure lastFailure() { return failure; }
std::string hotspotName() {
  uint8_t mac[6]{}; esp_efuse_mac_get_default(mac);
  char name[20]; snprintf(name, sizeof(name), "EPD29-%02X%02X", mac[4], mac[5]);
  return name;
}
bool stationReady() {
  esp_netif_ip_info_t ip{};
  wifi_ap_record_t ap{};
  return started && staNetif && esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
    esp_netif_get_ip_info(staNetif, &ip) == ESP_OK && ip.ip.addr != 0;
}
operation::Result scan(std::vector<Network>& out, operation::Cancel cancel) {
  using operation::Result;
  if (cancel.requested()) return Result::Cancelled;
  if (!started || !portalActive) return Result::Failed;
  wifi_scan_config_t cfg{};
  cfg.show_hidden = false;
  cfg.scan_time.active.min = 60; cfg.scan_time.active.max = 120;
  struct ScanState { EventGroupHandle_t events; std::atomic<bool> ok{false}; };
  ScanState state{xEventGroupCreate()};
  if (!state.events) return Result::Failed;
  esp_event_handler_instance_t handler = nullptr;
  const auto callback = [](void* arg, esp_event_base_t, int32_t, void* data) {
    auto& scan = *static_cast<ScanState*>(arg);
    scan.ok = static_cast<wifi_event_sta_scan_done_t*>(data)->status == 0;
    xEventGroupSetBits(scan.events, BIT0);
  };
  if (esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, callback, &state, &handler) != ESP_OK) {
    vEventGroupDelete(state.events); return Result::Failed;
  }
  const bool launched = esp_wifi_scan_start(&cfg, false) == ESP_OK;
  bool done = false;
  const auto deadline = nowMs() + 5000;
  while (launched && !done && !cancel.requested() && static_cast<int32_t>(deadline - nowMs()) > 0)
    done = xEventGroupWaitBits(state.events, BIT0, pdTRUE, pdFALSE, pdMS_TO_TICKS(50)) & BIT0;
  if (!done) esp_wifi_scan_stop();
  esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, handler);
  vEventGroupDelete(state.events);
  if (cancel.requested()) { esp_wifi_clear_ap_list(); return Result::Cancelled; }
  if (!done || !state.ok) { esp_wifi_clear_ap_list(); return Result::Failed; }
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK) { esp_wifi_clear_ap_list(); return Result::Failed; }
  count = std::min<uint16_t>(count, 40);
  std::vector<wifi_ap_record_t> records(count);
  if (count && esp_wifi_scan_get_ap_records(&count, records.data()) != ESP_OK) { esp_wifi_clear_ap_list(); return Result::Failed; }
  esp_wifi_clear_ap_list();
  out.clear();
  for (const auto& ap : records) {
    const std::string name(reinterpret_cast<const char*>(ap.ssid), strnlen(reinterpret_cast<const char*>(ap.ssid), 32));
    if (name.empty()) continue;
    const bool secure = ap.authmode != WIFI_AUTH_OPEN;
    auto existing = std::find_if(out.begin(), out.end(), [&](const Network& n) { return n.ssid == name && n.secure == secure; });
    if (existing == out.end()) out.push_back({name, ap.rssi, secure});
    else existing->rssi = std::max(existing->rssi, static_cast<int>(ap.rssi));
  }
  std::sort(out.begin(), out.end(), [](const Network& a, const Network& b) { return a.rssi > b.rssi; });
  return Result::Ok;
}

bool running() { return started; }

void stop() {
  portalActive = false;
  if (started) {
    esp_wifi_stop();
    started = false;
  }
  trace::radioOff();
}

}  // namespace wifi
