#include "net/station_attempt.h"
#include "net/wifi.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

namespace wifi {
namespace {
constexpr EventBits_t kIp = BIT0, kLost = BIT1, kScan = BIT2;
uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
uint32_t left(uint32_t deadline) {
  const int32_t ms = static_cast<int32_t>(deadline - nowMs());
  return ms > 0 ? static_cast<uint32_t>(ms) : 0;
}
struct Attempt {
  operation::Cancel cancel;
  EventGroupHandle_t events = nullptr;
  esp_event_handler_instance_t wifiHandler = nullptr, ipHandler = nullptr;
  std::atomic<uint16_t> reason{0};
  std::atomic<bool> associated{false};
  std::atomic<bool> scanOk{false};
  ~Attempt() {
    if (wifiHandler) esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifiHandler);
    if (ipHandler) esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ipHandler);
    if (events) vEventGroupDelete(events);
  }
  static void event(void* arg, esp_event_base_t base, int32_t id, void* data) {
    auto& a = *static_cast<Attempt*>(arg);
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) xEventGroupSetBits(a.events, kIp);
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) a.associated = true;
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
      a.reason = static_cast<wifi_event_sta_disconnected_t*>(data)->reason;
      a.associated = false;
      xEventGroupSetBits(a.events, kLost);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
      a.scanOk = static_cast<wifi_event_sta_scan_done_t*>(data)->status == 0;
      xEventGroupSetBits(a.events, kScan);
    }
  }
  bool init() {
    events = xEventGroupCreate();
    return events && esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event, this, &wifiHandler) == ESP_OK &&
      esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event, this, &ipHandler) == ESP_OK;
  }
  EventBits_t wait(EventBits_t bits, uint32_t deadline) {
    while (!cancel.requested() && left(deadline)) {
      const auto got = xEventGroupWaitBits(events, bits, pdTRUE, pdFALSE,
          pdMS_TO_TICKS(std::min<uint32_t>(50, left(deadline))));
      if (cancel.requested()) return 0;
      if (got & bits) return got;
    }
    return 0;
  }
  void disconnect(uint32_t deadline) {
    xEventGroupClearBits(events, kIp | kLost);
    if (esp_wifi_disconnect() == ESP_OK) wait(kLost, nowMs() + std::min<uint32_t>(100, left(deadline)));
    associated = false;
    reason = 0;
    xEventGroupClearBits(events, kIp | kLost);
  }
  ConnectResult failure(ConnectStage stage) const {
    if (cancel.requested()) return {ConnectStatus::Cancelled, 0, stage};
    const uint16_t why = reason.load();
    const bool auth = why == WIFI_REASON_AUTH_FAIL || why == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                      why == WIFI_REASON_HANDSHAKE_TIMEOUT || why == WIFI_REASON_AUTH_EXPIRE;
    return {auth ? ConnectStatus::AuthFailed : associated ? ConnectStatus::IpTimeout : ConnectStatus::Timeout,
            why, associated ? ConnectStage::Dhcp : stage};
  }
};
}

ConnectResult stationAttempt(const std::string& ssid, const std::string& password,
                             const WifiHint& hint, bool portalActive, bool& started,
                             uint32_t deadlineMs, operation::Cancel cancel) {
  if (cancel.requested()) return {ConnectStatus::Cancelled};
  Attempt a;
  a.cancel = cancel;
  if (!a.init()) return {};
  if (started) a.disconnect(deadlineMs);
  wifi_config_t config{};
  memcpy(config.sta.ssid, ssid.data(), std::min(ssid.size(), sizeof(config.sta.ssid)));
  memcpy(config.sta.password, password.data(), std::min(password.size(), sizeof(config.sta.password)));
  config.sta.threshold.authmode = password.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WEP;
  config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  config.sta.scan_method = WIFI_FAST_SCAN;
  if (esp_wifi_set_mode(portalActive ? WIFI_MODE_APSTA : WIFI_MODE_STA) != ESP_OK ||
      esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK) return {};
  if (!started) {
    if (esp_wifi_start() != ESP_OK) return {};
    started = true;
  }
  if (hintValid(hint, ssid)) {
    config.sta.bssid_set = true;
    memcpy(config.sta.bssid, hint.bssid, sizeof(hint.bssid));
    config.sta.channel = hint.channel;
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK || esp_wifi_connect() != ESP_OK) return {};
    const auto fastDeadline = nowMs() + std::min<uint32_t>(2500, left(deadlineMs));
    auto bits = a.wait(kIp | kLost, fastDeadline);
    if (bits & kIp) return {ConnectStatus::Connected, 0, ConnectStage::FastConnect};
    // The saved AP was found. Give DHCP the remaining budget, not another scan.
    if (a.associated) {
      bits = a.wait(kIp | kLost, deadlineMs);
      return bits & kIp ? ConnectResult{ConnectStatus::Connected, 0, ConnectStage::Dhcp} : a.failure(ConnectStage::Dhcp);
    }
    a.disconnect(deadlineMs);
    if (cancel.requested()) return {ConnectStatus::Cancelled};
    config.sta.bssid_set = false;
    config.sta.channel = 0;
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK) return {};
  }

  // A disconnect reason alone cannot prove absence (security, weak AP, driver
  // failure and DHCP must never lock the device into button-only sleep).
  // Directed active probes across every channel also find a hidden saved SSID.
  wifi_scan_config_t scan{};
  scan.ssid = reinterpret_cast<uint8_t*>(const_cast<char*>(ssid.c_str()));
  scan.channel = 0; scan.show_hidden = true; scan.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  scan.scan_time.active.min = 120; scan.scan_time.active.max = 160;
  a.scanOk = false;
  xEventGroupClearBits(a.events, kScan);
  if (!left(deadlineMs)) return {ConnectStatus::Timeout, 0, ConnectStage::Scan};
  if (cancel.requested()) return {ConnectStatus::Cancelled};
  if (esp_wifi_scan_start(&scan, false) != ESP_OK) return {ConnectStatus::DriverError, 0, ConnectStage::Scan};
  const auto scanned = a.wait(kScan, deadlineMs);
  if (!(scanned & kScan) || !a.scanOk) {
    esp_wifi_scan_stop(); esp_wifi_clear_ap_list();
    if (cancel.requested()) return {ConnectStatus::Cancelled, 0, ConnectStage::Scan};
    return {scanned & kScan ? ConnectStatus::DriverError : ConnectStatus::Timeout, 0, ConnectStage::Scan};
  }
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK) {
    esp_wifi_clear_ap_list(); return {ConnectStatus::DriverError, 0, ConnectStage::Scan};
  }
  if (scanOutcome(true, count) == ConnectStatus::NetworkNotFound) {
    esp_wifi_clear_ap_list(); return {ConnectStatus::NetworkNotFound, 0, ConnectStage::Scan};
  }
  // The scan result list is RSSI ordered. Connect to the newly found AP/channel,
  // including a changed BSSID, without spending the budget scanning twice.
  wifi_ap_record_t ap{};
  uint16_t one = 1;
  const auto read = esp_wifi_scan_get_ap_records(&one, &ap);
  esp_wifi_clear_ap_list();
  if (cancel.requested()) return {ConnectStatus::Cancelled};
  if (read != ESP_OK || one != 1) return {ConnectStatus::DriverError, 0, ConnectStage::Scan};
  config.sta.bssid_set = true; config.sta.channel = ap.primary;
  memcpy(config.sta.bssid, ap.bssid, sizeof(ap.bssid));
  if (!left(deadlineMs)) return {ConnectStatus::Timeout, 0, ConnectStage::Association};
  a.reason = 0;
  xEventGroupClearBits(a.events, kIp | kLost);
  if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK || esp_wifi_connect() != ESP_OK)
    return {ConnectStatus::DriverError, 0, ConnectStage::Association};
  const auto connected = a.wait(kIp | kLost, deadlineMs);
  return connected & kIp ? ConnectResult{ConnectStatus::Connected, 0, ConnectStage::Dhcp} : a.failure(ConnectStage::Association);
}
} // namespace wifi
