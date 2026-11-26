#include "portal/portal.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "board/retained.h"
#include "net/wifi.h"
#include "net/time_sync.h"
#include "portal/captive_dns.hpp"
#include "weather/weather.h"
extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
namespace portal {
namespace {
const char* TAG = "portal";
// Sockets in use while the portal runs: httpd sessions plus its 3 internal
// sockets (listen, control, temporary control sender for LRU purge), the
// captive DNS socket, and one outbound HTTPS client (DNS and SNTP use raw PCBs).
constexpr int kHttpSessions = 7;
static_assert(CONFIG_LWIP_MAX_SOCKETS >= kHttpSessions + 3 + 1 + 1,
              "CONFIG_LWIP_MAX_SOCKETS leaves no socket for HTTPS during setup");
struct Delete { void operator()(cJSON* p) const { cJSON_Delete(p); } };
using Json = std::unique_ptr<cJSON, Delete>;
enum class Work { None, Scan, Connect, Location, Search };
struct Session {
  operation::Cancel cancel;
  Draft draft;
  AppConfig* target;
  const char* dir;
  SemaphoreHandle_t mutex;
  int64_t deadline;
  bool saved = false, stopping = false, completionSeen = false;
  int64_t committedAt = 0;
  bool busy = false;
  bool phoneClock = false;  // clock came from the phone; NTP replaces it after connect
  Work work = Work::None;
  uint32_t jobId = 0;
  std::string jobKind, jobState = "idle", error, query;
  std::vector<wifi::Network> networks;
  std::vector<weather::Location> results;
};
struct Lock {
  SemaphoreHandle_t mutex;
  explicit Lock(Session& s) : mutex(s.mutex) { xSemaphoreTake(mutex, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mutex); }
};
Session& session(httpd_req_t* req) { return *static_cast<Session*>(req->user_ctx); }
int remaining(Session& s) { return static_cast<int>(std::max<int64_t>(0, (s.deadline - esp_timer_get_time()) / 1000000)); }
bool open(Session& s) {
  return !s.saved && !s.stopping && !s.cancel.requested() && esp_timer_get_time() < s.deadline;
}
esp_err_t json(httpd_req_t* req, cJSON* doc, int code = 200) {
  httpd_resp_set_status(req, code == 200 ? "200 OK" : code == 202 ? "202 Accepted" : code == 400 ? "400 Bad Request" :
      code == 409 ? "409 Conflict" : code == 410 ? "410 Gone" : code == 503 ? "503 Service Unavailable" : "500 Internal Server Error");
  httpd_resp_set_type(req, "application/json; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char* text = cJSON_PrintUnformatted(doc);
  const auto result = httpd_resp_sendstr(req, text ? text : "{}");
  cJSON_free(text); cJSON_Delete(doc); return result;
}
esp_err_t error(httpd_req_t* req, int code, const std::string& message) {
  cJSON* doc = cJSON_CreateObject(); cJSON_AddStringToObject(doc, "error", message.c_str());
  return json(req, doc, code);
}
bool body(httpd_req_t* req, std::string& out) {
  if (req->content_len == 0 || req->content_len > 2048) return false;
  out.resize(req->content_len);
  size_t read = 0;
  const int64_t deadline = esp_timer_get_time() + 5000000;
  while (read < out.size() && esp_timer_get_time() < deadline) {
    const int n = httpd_req_recv(req, out.data() + read, out.size() - read);
    if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
    if (n <= 0) return false;
    read += n;
  }
  return read == out.size() && out.find('\0') == std::string::npos;
}
cJSON* configJson(const Draft& draft) {
  const auto& c = draft.config;
  cJSON* doc = cJSON_CreateObject();
  cJSON_AddStringToObject(doc, "wifi_ssid", c.wifiSsid.c_str());
  cJSON_AddBoolToObject(doc, "has_wifi_password", !c.wifiPassword.empty());
  cJSON_AddBoolToObject(doc, "open_network", draft.openNetwork);
  cJSON_AddBoolToObject(doc, "location_auto", c.locationAuto);
  cJSON_AddStringToObject(doc, "location_id", c.locationId.c_str());
  cJSON_AddStringToObject(doc, "location_name", c.locationName.c_str());
  cJSON_AddStringToObject(doc, "screen", c.epdType.c_str());
  cJSON_AddNumberToObject(doc, "showtime", c.showTime);
  cJSON_AddNumberToObject(doc, "interval_minutes", c.sleepMinutes);
  cJSON_AddNumberToObject(doc, "start", c.startHour); cJSON_AddNumberToObject(doc, "end", c.endHour);
  // Same spelling as config.json ("weather,calendar,chart,list", "sh000001,...").
  static const char* const names[] = {"weather", "calendar", "chart", "list"};
  std::string pages, stocks;
  for (uint8_t p : c.pages) if (p < 4) { if (!pages.empty()) pages += ','; pages += names[p]; }
  for (const auto& code : c.stocks) { if (!stocks.empty()) stocks += ','; stocks += code; }
  cJSON_AddStringToObject(doc, "pages", pages.c_str());
  cJSON_AddStringToObject(doc, "stocks", stocks.c_str());
  return doc;
}
esp_err_t root(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}
esp_err_t status(httpd_req_t* req) {
  auto& s = session(req); Lock guard(s);
  const bool connected = s.draft.wifiReady && wifi::stationReady();
  cJSON* doc = cJSON_CreateObject();
  cJSON_AddNumberToObject(doc, "remaining_seconds", remaining(s));
  cJSON_AddStringToObject(doc, "phase", s.saved ? "finished" : open(s) ? "open" : "expired");
  cJSON_AddBoolToObject(doc, "busy", s.busy);
  cJSON_AddBoolToObject(doc, "wifi_ready", connected);
  cJSON_AddBoolToObject(doc, "weather_ready", connected && s.draft.weatherReady);
  cJSON_AddNumberToObject(doc, "revision", s.draft.revision);
  cJSON* job = cJSON_AddObjectToObject(doc, "job");
  cJSON_AddNumberToObject(job, "id", s.jobId); cJSON_AddStringToObject(job, "kind", s.jobKind.c_str());
  cJSON_AddStringToObject(job, "state", s.jobState.c_str()); cJSON_AddStringToObject(job, "error", s.error.c_str());
  cJSON* nets = cJSON_AddArrayToObject(doc, "networks");
  for (const auto& n : s.networks) {
    cJSON* item = cJSON_CreateObject(); cJSON_AddStringToObject(item, "ssid", n.ssid.c_str());
    cJSON_AddNumberToObject(item, "rssi", n.rssi); cJSON_AddBoolToObject(item, "secure", n.secure); cJSON_AddItemToArray(nets, item);
  }
  cJSON* results = cJSON_AddArrayToObject(doc, "results");
  for (const auto& place : s.results) {
    cJSON* item = cJSON_CreateObject(); cJSON_AddStringToObject(item, "id", place.id.c_str());
    cJSON_AddStringToObject(item, "name", place.name.c_str()); cJSON_AddItemToArray(results, item);
  }
  cJSON* place = cJSON_AddObjectToObject(doc, "location");
  cJSON_AddStringToObject(place, "name", s.draft.config.locationName.c_str());
  const auto& w = s.draft.weather;
  const std::string summary = s.draft.weatherReady ? w.nowText + " · " + w.nowTemp + "℃" : "";
  cJSON_AddStringToObject(place, "weather", summary.c_str());
  return json(req, doc);
}
esp_err_t getConfig(httpd_req_t* req) {
  auto& s = session(req); Lock guard(s);
  return json(req, configJson(s.draft));
}
esp_err_t setConfig(httpd_req_t* req) {
  std::string input;
  if (!body(req, input)) return error(req, 400, "设置内容不完整");
  auto& s = session(req); Lock guard(s);
  if (!open(s)) return error(req, 410, "设置窗口已结束");
  if (s.busy) return error(req, 409, "正在验证，请稍候");
  std::string message;
  if (!applyPatch(input, s.draft, message)) return error(req, 400, message);
  return json(req, configJson(s.draft));
}
esp_err_t enqueue(httpd_req_t* req, Work work, const char* kind, const std::string& patch = "", const std::string& query = "") {
  auto& s = session(req); Lock guard(s);
  if (!open(s)) return error(req, 410, "设置窗口已结束");
  if (s.busy) return error(req, 409, "正在处理，请稍候");
  std::string message;
  if (!patch.empty() && !applyPatch(patch, s.draft, message)) return error(req, 400, message);
  if ((work == Work::Location || work == Work::Search) && (!s.draft.wifiReady || !wifi::stationReady()))
    return error(req, 409, "请先连接并验证 Wi-Fi");
  if (work == Work::Connect) { s.draft.wifiReady = false; s.draft.weatherReady = false; }
  if (work == Work::Location) s.draft.weatherReady = false;
  s.work = work; s.busy = true; ++s.jobId; s.jobKind = kind; s.jobState = "running"; s.error.clear(); s.query = query;
  cJSON* doc = cJSON_CreateObject(); cJSON_AddNumberToObject(doc, "job_id", s.jobId);
  return json(req, doc, 202);
}
esp_err_t scan(httpd_req_t* req) { return enqueue(req, Work::Scan, "scan"); }
esp_err_t connect(httpd_req_t* req) {
  std::string input;
  if (!body(req, input)) return error(req, 400, "请输入 Wi-Fi 名称和密码");
  return enqueue(req, Work::Connect, "connect", input);
}
esp_err_t location(httpd_req_t* req) {
  std::string input;
  if (req->method == HTTP_POST && !body(req, input)) return error(req, 400, "请选择天气地区");
  return enqueue(req, Work::Location, "location", input);
}
std::string decode(const char* input) {
  std::string result;
  auto hex = [](char c) { return c >= '0' && c <= '9' ? c-'0' : c >= 'A' && c <= 'F' ? c-'A'+10 : c >= 'a' && c <= 'f' ? c-'a'+10 : -1; };
  for (size_t i = 0; input[i]; ++i) {
    if (input[i] == '%' && input[i+1] && input[i+2] && hex(input[i+1]) >= 0 && hex(input[i+2]) >= 0) {
      result += static_cast<char>(hex(input[i+1])*16 + hex(input[i+2])); i += 2;
    } else result += input[i] == '+' ? ' ' : input[i];
  }
  return result;
}
esp_err_t search(httpd_req_t* req) {
  char query[256], value[200];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "q", value, sizeof(value)) != ESP_OK) return error(req, 400, "请输入城市或区县");
  const auto decoded = decode(value);
  if (decoded.find('\0') != std::string::npos || decoded.empty() || decoded.size() > 64) return error(req, 400, "地区名称过长或无效");
  return enqueue(req, Work::Search, "search", "", decoded);
}
esp_err_t timeSync(httpd_req_t* req) {
  std::string input;
  if (!body(req, input)) return error(req, 400, "时间数据不完整");
  Json doc(cJSON_Parse(input.c_str()));
  const cJSON* epoch = cJSON_GetObjectItemCaseSensitive(doc.get(), "epoch");
  if (!cJSON_IsNumber(epoch) || !std::isfinite(epoch->valuedouble) || epoch->valuedouble < 1609459200 ||
      epoch->valuedouble > 4102444799.0 || floor(epoch->valuedouble) != epoch->valuedouble)
    return error(req, 400, "手机时间无效，请检查手机时间");
  auto& s = session(req); Lock guard(s);
  if (!open(s)) return error(req, 410, "设置窗口已结束");
  if (s.busy) return error(req, 409, "正在处理，请稍候");
  // The phone clock only bootstraps an untrusted device clock (first TLS
  // request and the schedule). It never replaces NTP or HTTP Date time.
  const bool trusted = retained::state().timeValid && timesync::now() >= 1609459200;
  if (!trusted) {
    const uint32_t t = static_cast<uint32_t>(epoch->valuedouble);
    if (s.draft.weatherReady && weather::localDate(t) != s.draft.weather.date) s.draft.weatherReady = false;
    timesync::set(t); retained::state().timeValid = true; s.phoneClock = true;
  }
  cJSON* reply = cJSON_CreateObject();
  cJSON_AddBoolToObject(reply, "applied", !trusted);
  return json(req, reply);
}
esp_err_t finish(httpd_req_t* req) {
  auto& s = session(req); Lock guard(s);
  if (s.saved) return json(req, cJSON_CreateObject());  // safe retry of acknowledged commit
  if (!open(s)) return error(req, 410, "设置窗口已结束");
  if (s.busy) return error(req, 409, "正在验证，请稍候");
  if (!wifi::stationReady()) { s.draft.wifiReady = false; s.draft.weatherReady = false; }
  if (s.draft.weather.date != weather::localDate(timesync::now())) s.draft.weatherReady = false;
  std::string message;
  if (!canFinish(s.draft)) return error(req, 409, "请先验证 Wi-Fi 和天气");
  // The locked open() check admits the commit before a later exit request.
  // Never interrupt an atomic config save halfway through its file swap.
  if (!commit(s.dir, s.draft, *s.target, message)) return error(req, 500, message);
  s.saved = true; s.committedAt = esp_timer_get_time();
  return json(req, cJSON_CreateObject());
}
esp_err_t finishAck(httpd_req_t* req) {
  auto& s = session(req); Lock guard(s);
  if (!s.saved) return error(req, 409, "设置尚未完成");
  s.completionSeen = true;
  return json(req, cJSON_CreateObject());
}
esp_err_t redirect(httpd_req_t* req, httpd_err_code_t) {
  if (std::string(req->uri).rfind("/api/", 0) == 0 || std::string(req->uri) == "/reset" || std::string(req->uri) == "/saveconfig")
    return error(req, 400, "接口已更新，请刷新设置页面");
  httpd_resp_set_status(req, "302 Found"); httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store"); return httpd_resp_sendstr(req, "");
}
void execute(Session& s) {
  Work work; AppConfig cfg; std::string query; uint32_t budget; bool phoneClock;
  {
    Lock guard(s);
    if (!open(s) || !s.busy || s.work == Work::None) return;
    work = s.work; s.work = Work::None; cfg = s.draft.config; query = s.query; phoneClock = s.phoneClock;
    budget = static_cast<uint32_t>(std::max<int64_t>(0, (s.deadline - esp_timer_get_time()) / 1000));
  }
  bool ok = false, ntpSynced = false; std::string message;
  std::vector<wifi::Network> networks;
  std::vector<weather::Location> results;
  weather::Result fetched;
  if (budget < 15000) message = "剩余设置时间不足，请重新进入设置";
  else if (work == Work::Scan) { ok = wifi::scan(networks, s.cancel) == operation::Result::Ok; if (!ok) message = "扫描失败，请重新扫描或手动输入"; }
  else if (work == Work::Connect) {
    WifiHint hint{};
    ok = wifi::connect(cfg.wifiSsid, cfg.wifiPassword, hint, s.cancel).connected();
    if (!ok) {
      switch (wifi::lastFailure()) {
        case wifi::Failure::Authentication: message = "密码不正确，请检查后重试"; break;
        case wifi::Failure::NotFound: message = "未找到这个 Wi-Fi，请确认名称和 2.4 GHz 网络"; break;
        default: message = "连接超时，请靠近路由器后重试";
      }
    } else if ((phoneClock || !retained::state().timeValid) &&
               timesync::syncNtp(3000, s.cancel) == operation::Result::Ok) {
      retained::state().timeValid = true; retained::state().lastNtpSync = timesync::now(); ntpSynced = true;
    }
  } else if (!retained::state().timeValid || timesync::now() < 1609459200) message = "请同步手机时间后重试";
  else if (work == Work::Search) ok = weather::search(query, results, message, std::min<uint32_t>(12000, budget), s.cancel) == operation::Result::Ok;
  else if (work == Work::Location) {
    if (cfg.locationAuto) { cfg.locationId.clear(); cfg.locationName.clear(); }
    fetched = weather::fetch(cfg, timesync::now(), std::min<uint32_t>(22000, budget), s.cancel);
    ok = fetched.ok; message = fetched.error;
  }
  Lock guard(s);
  if (!open(s)) { s.busy = false; s.jobState = "failed"; s.error = "设置窗口已结束"; return; }
  if (work == Work::Scan && ok) s.networks = networks;
  if (work == Work::Search) s.results = results;
  if (work == Work::Connect) { s.draft.wifiReady = ok; s.draft.weatherReady = false; }
  if (work == Work::Location && ok) {
    s.draft.weather = fetched.data; s.draft.weatherReady = true;
    s.draft.config.locationId = fetched.location.id; s.draft.config.locationName = fetched.location.name;
    s.draft.config.city = fetched.data.city; s.draft.config.legacyLocation = false;
    if (fetched.serverTime) { timesync::set(fetched.serverTime); retained::state().timeValid = true; s.phoneClock = false; }
  }
  if (ntpSynced) s.phoneClock = false;
  s.busy = false; s.jobState = ok ? "done" : "failed"; s.error = message;
}
} // namespace
Exit run(AppConfig& cfg, bool haveConfig, const char* dir, uint32_t timeoutMs, Complete complete,
         Ready ready, operation::Cancel cancel) {
  Session s{}; s.draft.config = haveConfig ? cfg : AppConfig{};
  if (!haveConfig) {  // keep the caller's (detected) screen as the default
    s.draft.config.epdType = cfg.epdType;
    s.draft.config.epdModel = cfg.epdModel;
  }
  s.cancel = cancel;
  if (cancel.requested()) return Exit::Cancelled;
  s.draft.savedConfig = s.draft.config;
  s.draft.openNetwork = haveConfig && cfg.wifiPassword.empty();
  s.target = &cfg; s.dir = dir; s.mutex = xSemaphoreCreateMutex();
  if (!s.mutex) return Exit::Error;
  if (!wifi::startAccessPoint()) { vSemaphoreDelete(s.mutex); return Exit::Error; }
  s.deadline = esp_timer_get_time() + static_cast<int64_t>(timeoutMs) * 1000;
  CaptiveDns dns;
  if (dns.Start() != ESP_OK) ESP_LOGW(TAG, "captive DNS unavailable; manual URL remains available");
  httpd_config_t options = HTTPD_DEFAULT_CONFIG();
  // Phones may keep every session open (keep-alive, OS connectivity probes
  // redirected by the captive DNS). The device's own HTTPS location/weather
  // request must still find a free socket, or it fails after Wi-Fi connects.
  options.max_open_sockets = kHttpSessions;
  options.max_uri_handlers = 16; options.stack_size = 8192; options.recv_wait_timeout = 2;
  options.send_wait_timeout = 2; options.lru_purge_enable = true;
  httpd_handle_t server = nullptr;
  if (httpd_start(&server, &options) != ESP_OK) { dns.Stop(); wifi::stop(); vSemaphoreDelete(s.mutex); return Exit::Error; }
  struct Route { const char* uri; httpd_method_t method; esp_err_t (*handler)(httpd_req_t*); };
  const Route routes[] = {{"/",HTTP_GET,root},{"/index",HTTP_GET,root},
    {"/api/v1/status",HTTP_GET,status},{"/api/v1/config",HTTP_GET,getConfig},{"/api/v1/config",HTTP_POST,setConfig},
    {"/api/v1/wifi/scan",HTTP_GET,scan},{"/api/v1/wifi/connect",HTTP_POST,connect},
    {"/api/v1/location",HTTP_GET,location},{"/api/v1/location",HTTP_POST,location},
    {"/api/v1/location/search",HTTP_GET,search},{"/api/v1/time/sync",HTTP_POST,timeSync},{"/api/v1/finish",HTTP_POST,finish},
    {"/api/v1/finish/ack",HTTP_POST,finishAck}};
  bool registered = true;
  for (const auto& route : routes) {
    httpd_uri_t uri{}; uri.uri = route.uri; uri.method = route.method; uri.handler = route.handler; uri.user_ctx = &s;
    if (httpd_register_uri_handler(server, &uri) != ESP_OK) registered = false;
  }
  httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, redirect);
  httpd_register_err_handler(server, HTTPD_405_METHOD_NOT_ALLOWED, redirect);
  if (registered && ready) ready();  // only advertise a usable AP and HTTP server
  ESP_LOGI(TAG, "setup ready; window %lu seconds", static_cast<unsigned long>(timeoutMs / 1000));
  while (registered) {
    {
      Lock guard(s);
      // Retain status long enough to recover a lost commit response. A client
      // acknowledgment ends this grace immediately; no second flash write.
      if (s.saved) {
        if (s.cancel.requested() || s.completionSeen || esp_timer_get_time() - s.committedAt >= 15000000) break;
      } else if (!open(s)) break;
    }
    execute(s);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  { Lock guard(s); s.stopping = true; }
  if (s.saved) vTaskDelay(pdMS_TO_TICKS(800)); // committed response leaves before closing
  httpd_stop(server);
  if (s.saved && complete) complete(cfg, s.draft.weather);
  dns.Stop(); wifi::stop(); vSemaphoreDelete(s.mutex);
  ESP_LOGI(TAG, "setup closed; committed=%d", s.saved);
  return s.saved ? Exit::Saved : cancel.requested() ? Exit::Cancelled :
         registered && esp_timer_get_time() >= s.deadline ? Exit::Timeout : Exit::Error;
}
} // namespace portal
