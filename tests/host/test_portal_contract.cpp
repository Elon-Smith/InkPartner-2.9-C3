// Real portal HTTP handlers + real draft rules (portal_state.cpp) + real
// config save (app_config.cpp) on a host directory. Only the radio, weather
// service, clocks and the HTTP transport are faked. Requests follow the order
// index.html sends them. From the 2026-11-10 secondary audit (F3/F4).
#include "check.h"
#include "board/retained.h"
#include "esp_http_server.h"
#include "net/time_sync.h"
#include "net/wifi.h"
#include "portal/captive_dns.hpp"
#include "portal/portal.h"
#include "weather/weather.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <vector>

extern const char index_html_start[] asm("_binary_index_html_start") = "html";
extern const char index_html_end[] asm("_binary_index_html_end") = "";

namespace audit {
constexpr uint32_t kNoon = 1794283200;  // 2026-11-10 12:00:00 +08:00
uint64_t monoMs = 0;
uint32_t deviceNow = kNoon;
int clockSets = 0;
bool cancelled = false, stationUp = false;
int connects = 0, fetches = 0, searches = 0, completes = 0, ntpSyncs = 0;
uint32_t serverTime = 0;  // HTTP Date of the weather response (0: none)
bool ntpFails = false;
std::string lastConnectPassword, lastSearch;
RetainedState state;
std::map<std::string, httpd_uri_t> routes;
esp_err_t (*errHandler)(httpd_req_t*, httpd_err_code_t) = nullptr;
std::vector<std::function<void()>> steps;
size_t nextStep = 0;
struct Reply { std::string status, body; };

Reply call(const std::string& path, httpd_method_t method, const std::string& body = "") {
  std::string uri = path, key = path.substr(0, path.find('?')) + (method == HTTP_POST ? " POST" : " GET");
  httpd_req_t req{};
  req.uri = uri.c_str(); req.method = method; req.content_len = body.size(); req.input = body;
  auto it = routes.find(key);
  if (it == routes.end()) { CHECK(errHandler != nullptr); if (errHandler) errHandler(&req, HTTPD_404_NOT_FOUND); }
  else { req.user_ctx = it->second.user_ctx; it->second.handler(&req); }
  return {req.status.empty() ? "200 OK" : req.status, req.response};
}
std::string dir() { return check::path("build/host-tests/portal-config"); }
void reset() {
  monoMs = 0; deviceNow = kNoon; clockSets = 0; cancelled = stationUp = false;
  connects = fetches = searches = completes = ntpSyncs = 0; serverTime = 0; ntpFails = false; lastConnectPassword.clear(); lastSearch.clear();
  state = {}; state.timeValid = true; routes.clear(); errHandler = nullptr; steps.clear(); nextStep = 0;
  std::filesystem::remove_all(dir()); std::filesystem::create_directories(dir());
}
bool query(void*) { return cancelled; }
void complete(const AppConfig&, const WeatherData&) { ++completes; }
portal::Exit run(AppConfig cfg, bool haveConfig, const char* where = nullptr) {
  const std::string target = where ? where : dir();
  return portal::run(cfg, haveConfig, target.c_str(), 600000, complete, nullptr, {query, nullptr});
}
std::string read(const std::string& name) {
  std::ifstream in(dir() + "/" + name, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), {});
}
}  // namespace audit

// ---- fakes for the platform boundary -------------------------------------
int64_t esp_timer_get_time() { return static_cast<int64_t>(audit::monoMs) * 1000; }
void vTaskDelay(unsigned ms) {
  audit::monoMs += ms;
  if (ms != 50 || audit::cancelled) return;
  if (audit::nextStep < audit::steps.size()) audit::steps[audit::nextStep++]();
  else audit::cancelled = true;  // scenario finished: leave like a short press
}
int httpd_start(httpd_handle_t* s, const httpd_config_t*) { *s = reinterpret_cast<void*>(1); return ESP_OK; }
int httpd_stop(httpd_handle_t) { return ESP_OK; }
int httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t* r) {
  audit::routes[std::string(r->uri) + (r->method == HTTP_POST ? " POST" : " GET")] = *r; return ESP_OK;
}
int httpd_register_err_handler(httpd_handle_t, int code, esp_err_t (*h)(httpd_req_t*, httpd_err_code_t)) {
  if (code == HTTPD_404_NOT_FOUND) audit::errHandler = h;
  return ESP_OK;
}
int httpd_resp_set_status(httpd_req_t* r, const char* s) { r->status = s; return ESP_OK; }
int httpd_resp_set_type(httpd_req_t*, const char*) { return ESP_OK; }
int httpd_resp_set_hdr(httpd_req_t*, const char*, const char*) { return ESP_OK; }
int httpd_resp_sendstr(httpd_req_t* r, const char* s) { r->response = s; return ESP_OK; }
int httpd_resp_send(httpd_req_t* r, const char* s, int n) { if (s) r->response.assign(s, static_cast<size_t>(n)); return ESP_OK; }
int httpd_req_recv(httpd_req_t* r, char* out, size_t n) {
  n = std::min(n, r->input.size() - r->read); memcpy(out, r->input.data() + r->read, n); r->read += n; return int(n);
}
int httpd_req_get_url_query_str(httpd_req_t* r, char* out, size_t n) {
  const char* q = strchr(r->uri, '?');
  if (!q || strlen(q + 1) + 1 > n) return ESP_FAIL;
  strcpy(out, q + 1); return ESP_OK;
}
// Same semantics as IDF 5.5.5 httpd_parse.c: no percent-decoding.
int httpd_query_key_value(const char* qs, const char* key, char* val, size_t size) {
  const std::string s(qs), k = std::string(key) + "=";
  size_t p = s.rfind(k, 0) == 0 ? 0 : s.find("&" + k);
  if (p == std::string::npos) return ESP_FAIL;
  p += (p == 0 ? 0 : 1) + k.size();
  const std::string v = s.substr(p, s.find('&', p) - p);
  if (v.size() + 1 > size) return ESP_FAIL;
  strcpy(val, v.c_str()); return ESP_OK;
}
namespace retained { RetainedState& state() { return audit::state; } }
namespace timesync {
uint32_t now() { return audit::deviceNow; }
void set(uint32_t t) { audit::deviceNow = t; ++audit::clockSets; }
int64_t nowUs() { return static_cast<int64_t>(audit::deviceNow) * 1000000; }
operation::Result syncNtp(uint32_t, operation::Cancel) { ++audit::ntpSyncs; return audit::ntpFails ? operation::Result::Failed : operation::Result::Ok; }
}
namespace wifi {
bool startAccessPoint() { return true; }
bool accessPointJoined() { return true; }
void stop() {}
bool stationReady() { return audit::stationUp; }
Failure lastFailure() { return Failure::None; }
operation::Result scan(std::vector<Network>& out, operation::Cancel) { out = {{"Home", -40, true}}; return operation::Result::Ok; }
ConnectResult connect(const std::string&, const std::string& password, WifiHint&, operation::Cancel) {
  ++audit::connects; audit::lastConnectPassword = password; audit::stationUp = true; return {ConnectStatus::Connected};
}
}
namespace weather {
Result fetch(const AppConfig& c, uint32_t now, uint32_t, operation::Cancel) {
  ++audit::fetches; Result r; r.ok = true; r.failure = Failure::None;
  r.serverTime = audit::serverTime;
  r.data.date = localDate(now); r.data.city = "北京"; r.data.nowText = "晴"; r.data.nowTemp = "16";
  r.location = {c.locationId.empty() ? "101010100" : c.locationId, c.locationName.empty() ? "北京" : c.locationName};
  return r;
}
operation::Result search(const std::string& q, std::vector<Location>& out, std::string&, uint32_t, operation::Cancel) {
  ++audit::searches; audit::lastSearch = q; out = {{"101010100", "北京"}}; return operation::Result::Ok;
}
}
namespace portal { esp_err_t CaptiveDns::Start() { return ESP_OK; } void CaptiveDns::Stop() {} }

// ---- scenarios -------------------------------------------------------------
using audit::call;

// The page's connect flow: time/sync, wifi/connect, (poll), location.
static void connectAndLocate(uint32_t phoneEpoch) {
  audit::steps.push_back([=] { CHECK(call("/api/v1/time/sync", HTTP_POST, "{\"epoch\":" + std::to_string(phoneEpoch) + "}").status == "200 OK"); });
  audit::steps.push_back([] { CHECK(call("/api/v1/wifi/connect", HTTP_POST, R"({"wifi_ssid":"Home","password":"","open_network":false})").status == "202 Accepted"); });
  audit::steps.push_back([] { CHECK(call("/api/v1/location", HTTP_GET).status == "202 Accepted"); });
  audit::steps.push_back([] { CHECK(call("/api/v1/status", HTTP_GET).body.find("\"weather_ready\":true") != std::string::npos); });
}

TEST(portal_contract_page_flow_saves_v4_without_exposing_password) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse"; saved.locationAuto = true;
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    const auto cfg = call("/api/v1/config", HTTP_GET).body;
    CHECK(cfg.find("correct-horse") == std::string::npos);
    CHECK(cfg.find("\"has_wifi_password\":true") != std::string::npos);
    CHECK(call("/api/v1/status", HTTP_GET).body.find("correct-horse") == std::string::npos);
    CHECK(call("/api/v1/config", HTTP_POST, R"({"screen":"epd2in9d","showtime":1,"interval_minutes":60,"start":0,"end":24})").status == "200 OK");
    CHECK(call("/api/v1/time/sync", HTTP_POST, "{\"epoch\":" + std::to_string(audit::kNoon) + "}").status == "200 OK");
    CHECK(call("/api/v1/finish", HTTP_POST).status == "200 OK");
    CHECK(call("/api/v1/finish", HTTP_POST).status == "200 OK");  // retried finish is idempotent
    CHECK(call("/api/v1/finish/ack", HTTP_POST).status == "200 OK");
  });
  CHECK(audit::run(saved, true) == portal::Exit::Saved);
  CHECK(audit::lastConnectPassword == "correct-horse");  // blank password reused the saved one
  CHECK(audit::completes == 1);
  const auto json = audit::read("config.json");
  CHECK(json.find("\"config_version\":4") != std::string::npos);
  CHECK(json.find("qweather") == std::string::npos);
  CHECK(!std::filesystem::exists(audit::dir() + "/config.tmp"));
  CHECK(!std::filesystem::exists(audit::dir() + "/config.bak"));
}

TEST(portal_contract_pages_and_stock_codes_are_saved_in_order) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse"; saved.locationAuto = true;
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    CHECK(call("/api/v1/config", HTTP_GET).body.find("\"pages\":\"weather\"") != std::string::npos);
    CHECK(call("/api/v1/config", HTTP_POST, R"({"pages":"calendar,calendar"})").status == "400 Bad Request");
    CHECK(call("/api/v1/config", HTTP_POST, R"({"stocks":"600519"})").status == "400 Bad Request");
    const auto ok = call("/api/v1/config", HTTP_POST, R"({"pages":"list,weather,calendar","stocks":"SH600519, sz000001"})");
    CHECK(ok.status == "200 OK");
    CHECK(ok.body.find("\"pages\":\"list,weather,calendar\"") != std::string::npos);
    CHECK(ok.body.find("\"stocks\":\"sh600519,sz000001\"") != std::string::npos);
    CHECK(call("/api/v1/finish", HTTP_POST).status == "200 OK");
  });
  CHECK(audit::run(saved, true) == portal::Exit::Saved);
  const auto json = audit::read("config.json");
  CHECK(json.find("\"pages\":\"list,weather,calendar\"") != std::string::npos);
  CHECK(json.find("\"stocks\":\"sh600519,sz000001\"") != std::string::npos);
}

TEST(portal_contract_save_failure_keeps_window_and_reports_500) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] { CHECK(call("/api/v1/finish", HTTP_POST).status == "500 Internal Server Error"); });
  audit::steps.push_back([] { CHECK(call("/api/v1/status", HTTP_GET).body.find("\"phase\":\"open\"") != std::string::npos); });
  const std::string missing = audit::dir() + "/does-not-exist";
  CHECK(audit::run(saved, true, missing.c_str()) == portal::Exit::Cancelled);
  CHECK(audit::completes == 0);
}

TEST(portal_contract_legacy_and_unknown_api_paths_cannot_write) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  audit::steps.push_back([] {
    CHECK(call("/saveconfig", HTTP_POST, "ssid=x").status == "400 Bad Request");
    CHECK(call("/reset", HTTP_GET).status == "400 Bad Request");
    CHECK(call("/api/v1/config", HTTP_POST, R"({"qweather_api_key":"x"})").status == "400 Bad Request");
    CHECK(call("/api/v1/finish", HTTP_POST).status == "409 Conflict");  // nothing verified yet
    CHECK(call("/generate_204", HTTP_GET).status == "302 Found");      // captive-portal probe
  });
  CHECK(audit::run(saved, true) == portal::Exit::Cancelled);
  CHECK(!std::filesystem::exists(audit::dir() + "/config.json"));
}

TEST(portal_contract_search_query_is_decoded_once) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] { CHECK(call("/api/v1/location/search?q=%E5%8C%97%E4%BA%AC%2B1", HTTP_GET).status == "202 Accepted"); });
  audit::steps.push_back([] { CHECK(call("/api/v1/status", HTTP_GET).body.find("101010100") != std::string::npos); });
  audit::run(saved, true);
  CHECK(audit::lastSearch == "北京+1");
}

TEST(portal_contract_busy_job_rejects_concurrent_edits) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  audit::steps.push_back([] {
    CHECK(call("/api/v1/wifi/scan", HTTP_GET).status == "202 Accepted");
    CHECK(call("/api/v1/wifi/scan", HTTP_GET).status == "409 Conflict");
    CHECK(call("/api/v1/config", HTTP_POST, R"({"showtime":0})").status == "409 Conflict");
    CHECK(call("/api/v1/time/sync", HTTP_POST, R"({"epoch":1794283200})").status == "409 Conflict");
  });
  audit::run(saved, true);
}

// The phone clock never replaces a trusted (NTP / HTTP Date) device clock,
// although the page posts it before every connect and finish.
TEST(portal_contract_phone_time_never_replaces_trusted_clock) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  audit::state.lastNtpSync = audit::kNoon - 60;  // clock just came from NTP
  audit::steps.push_back([] {
    const auto r = call("/api/v1/time/sync", HTTP_POST, "{\"epoch\":" + std::to_string(audit::kNoon + 3600) + "}");
    CHECK(r.status == "200 OK" && r.body.find("\"applied\":false") != std::string::npos);
  });
  audit::run(saved, true);
  CHECK(audit::deviceNow == audit::kNoon && audit::clockSets == 0);
}

// A weather response's HTTP Date (one second, possibly cached) never replaces
// a fresh NTP clock; a trusted clock that has gone long without NTP (offline
// for weeks, minutes off) is synced again on connect.
TEST(portal_contract_http_date_never_replaces_ntp_and_stale_clock_resyncs) {
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  audit::reset(); audit::state.lastNtpSync = audit::kNoon - 60; audit::serverTime = audit::kNoon + 30;
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] { CHECK(audit::ntpSyncs == 0 && audit::clockSets == 0 && audit::deviceNow == audit::kNoon); });
  audit::run(saved, true);
  audit::reset(); audit::state.lastNtpSync = audit::kNoon - 30 * 86400; audit::serverTime = audit::kNoon + 30;
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    CHECK(audit::ntpSyncs == 1 && audit::state.lastNtpSync == audit::kNoon && audit::state.drift.anchorUnix == audit::kNoon);
    CHECK(audit::clockSets == 0);  // the NTP clock, not the HTTP Date
  });
  audit::run(saved, true);
  // A phone clock and no NTP: the HTTP Date replaces it, leaving no NTP anchor.
  audit::reset(); audit::state.timeValid = false; audit::deviceNow = 1000; audit::serverTime = audit::kNoon + 30;
  audit::ntpFails = true;
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    CHECK(audit::deviceNow == audit::kNoon + 30 && audit::state.timeValid && audit::state.drift.anchorUnix == 0);
  });
  audit::run(saved, true);
}

// Untrusted clock (cold boot without NTP): the phone time bootstraps it, the
// next successful connect replaces it with NTP, later phone posts are ignored.
TEST(portal_contract_phone_time_bootstraps_untrusted_clock_then_ntp) {
  audit::reset();
  audit::state.timeValid = false; audit::deviceNow = 1000;
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    CHECK(audit::ntpSyncs == 1 && audit::state.timeValid && audit::state.lastNtpSync == audit::kNoon);
    const auto r = call("/api/v1/time/sync", HTTP_POST, "{\"epoch\":" + std::to_string(audit::kNoon + 86400) + "}");
    CHECK(r.body.find("\"applied\":false") != std::string::npos);
    CHECK(call("/api/v1/finish", HTTP_POST).status == "200 OK");
  });
  CHECK(audit::run(saved, true) == portal::Exit::Saved);
  CHECK(audit::clockSets == 1 && audit::deviceNow == audit::kNoon);
}

// Weather verified before midnight is no longer valid after it: the device
// clock (not the phone) moves to the next day and finish answers 409. The
// page then offers "重试天气" (tools/test_portal_ui.cjs).
TEST(portal_contract_finish_after_midnight_needs_reverification) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse";
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    audit::deviceNow += 86400;
    CHECK(call("/api/v1/finish", HTTP_POST).status == "409 Conflict");
    CHECK(call("/api/v1/status", HTTP_GET).body.find("\"weather_ready\":false") != std::string::npos);
  });
  CHECK(audit::run(saved, true) == portal::Exit::Cancelled);
  CHECK(!std::filesystem::exists(audit::dir() + "/config.json"));
}

// Phone-set pages: content is validated, the device draws the preview, the
// photo is uploaded as 2048 raw bytes and written next to config.json.
TEST(portal_contract_page_content_preview_and_photo_are_saved) {
  audit::reset();
  AppConfig saved; saved.wifiSsid = "Home"; saved.wifiPassword = "correct-horse"; saved.locationAuto = true;
  static std::string photo;
  photo.assign(2048, ' '); photo[0] = static_cast<char>(0x80); photo[1] = 0; photo[2047] = 1;
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    const auto tooLong = call("/api/v1/config", HTTP_POST, R"({"countdown":{"name":"一二三四五六七八九"}})");
    CHECK(tooLong.status == "400 Bad Request" && tooLong.body.find("最多 8 个字") != std::string::npos);
    CHECK(call("/api/v1/config", HTTP_POST, R"({"countdown":{"name":"考研","date":"2026-12-19"},"pages":"countdown,weather"})").status == "200 OK");
    const auto pv = call("/api/v1/preview", HTTP_POST, R"({"page":"countdown","epoch":1794283200})");
    CHECK(pv.status == "200 OK" && pv.body.find("\"ready\":true") != std::string::npos);
    const size_t at = pv.body.find("\"frame\":\"") + 9;
    CHECK(pv.body.find('"', at) - at == 6316);  // base64 of the 4736-byte frame
    CHECK(call("/api/v1/preview", HTTP_POST, R"({"page":"card","epoch":1794283200})").body.find("\"ready\":false") != std::string::npos);
    CHECK(call("/api/v1/preview", HTTP_POST, R"({"page":"weather"})").status == "400 Bad Request");
    CHECK(call("/api/v1/photo", HTTP_GET).status == "404 Not Found");
    CHECK(call("/api/v1/photo", HTTP_POST, std::string(100, 'x')).status == "400 Bad Request");
    CHECK(call("/api/v1/photo", HTTP_POST, photo).status == "200 OK");
    CHECK(call("/api/v1/photo", HTTP_GET).body == photo);
    // The photo flag follows the upload, never the form.
    CHECK(call("/api/v1/config", HTTP_POST, R"({"anniversary":{"title":"我们在一起","date":"2023-05-20","photo":false}})").status == "200 OK");
    const auto cfg = call("/api/v1/config", HTTP_GET).body;
    CHECK(cfg.find("\"photo\":true") != std::string::npos && cfg.find("\"pages\":\"countdown,weather\"") != std::string::npos);
    CHECK(cfg.find("\"poem_count\":") != std::string::npos);
    CHECK(call("/api/v1/finish", HTTP_POST).status == "200 OK");
  });
  CHECK(audit::run(saved, true) == portal::Exit::Saved);
  const auto json = audit::read("config.json");
  CHECK(json.find("\"pages\":\"weather\"") != std::string::npos);
  CHECK(json.find("\"page_order\":\"countdown,weather\"") != std::string::npos);
  CHECK(json.find("考研") != std::string::npos && json.find("我们在一起") != std::string::npos);
  CHECK(audit::read("photo.bin") == photo);
  // Re-entering setup shows the saved photo; removing it deletes the file.
  AppConfig again;
  CHECK(config::load(audit::dir().c_str(), again) && again.anniversary.photo);
  audit::steps.clear(); audit::nextStep = 0; audit::cancelled = false;
  connectAndLocate(audit::kNoon);
  audit::steps.push_back([] {
    CHECK(call("/api/v1/photo", HTTP_GET).body == photo);
    CHECK(call("/api/v1/photo/remove", HTTP_POST).status == "200 OK");
    CHECK(call("/api/v1/finish", HTTP_POST).status == "200 OK");
  });
  CHECK(audit::run(again, true) == portal::Exit::Saved);
  CHECK(!std::filesystem::exists(audit::dir() + "/photo.bin"));
}
