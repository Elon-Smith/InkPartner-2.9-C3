#include "net/https.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"
#include "lwip/sockets.h"

namespace {
// Each DNS query owns its own result. Cancellation releases the caller's
// reference; a late TCP/IP callback releases the other. No callback accesses
// the caller's stack or a subsequent request's state.
struct DnsRequest {
  std::atomic<unsigned> references{2};
  std::atomic<bool> done{false};
  bool ok = false;
  ip_addr_t address{};
  std::string host;
  void release() { if (references.fetch_sub(1) == 1) delete this; }
};
void dnsFound(const char*, const ip_addr_t* address, void* arg) {
  auto* request = static_cast<DnsRequest*>(arg);
  if (address) { request->address = *address; request->ok = true; }
  request->done.store(true, std::memory_order_release);
  request->release();
}
void dnsStart(void* arg) {
  auto* request = static_cast<DnsRequest*>(arg);
  ip_addr_t address{};
  const err_t err = dns_gethostbyname_addrtype(request->host.c_str(), &address, dnsFound,
                                              request, LWIP_DNS_ADDRTYPE_IPV4);
  if (err != ERR_INPROGRESS) dnsFound(nullptr, err == ERR_OK ? &address : nullptr, request);
}
bool resolve(const std::string& host, int64_t deadline, operation::Cancel cancel, std::string& address) {
  auto* request = new (std::nothrow) DnsRequest;
  if (!request) return false;
  request->host = host;
  if (tcpip_try_callback(dnsStart, request) != ERR_OK) {
    request->release(); request->release(); return false;
  }
  while (!request->done.load(std::memory_order_acquire) && !cancel.requested() &&
         esp_timer_get_time() < deadline) vTaskDelay(pdMS_TO_TICKS(10));
  const bool ok = request->done.load(std::memory_order_acquire) && request->ok &&
                  !cancel.requested() && esp_timer_get_time() < deadline;
  if (ok) {
    char text[IPADDR_STRLEN_MAX]{};
    ipaddr_ntoa_r(&request->address, text, sizeof(text));
    address = text;
  }
  request->release();
  return ok;
}

struct Transfer {
  HttpResponse* result;
  operation::Cancel cancel;
  int64_t deadline;
  const HttpStream* stream;
  size_t received = 0;
  bool invalid = false, interrupted = false, complete = false;
};
// Never truncate a cache validator: that would send a different validator.
void headerValue(std::string& out, const char* value, size_t limit) {
  const size_t n = strnlen(value, limit + 1);
  if (n > limit) return;
  for (size_t i = 0; i < n; ++i) if (value[i] < 0x20 || value[i] == 0x7f) return;
  out.assign(value, n);
}
esp_err_t event(esp_http_client_event_t* e) {
  auto& t = *static_cast<Transfer*>(e->user_data);
  if (e->event_id == HTTP_EVENT_ON_DATA) {
    const size_t limit = t.stream ? 32768 : 16384;
    if (e->data_len < 0 || t.received + static_cast<size_t>(e->data_len) > limit) t.invalid = true;
    if (!t.invalid && !t.complete && e->data_len) {
      t.received += e->data_len;
      if (t.stream) {
        t.result->status = esp_http_client_get_status_code(e->client);
        if (t.result->status != 200) t.invalid = true;
        else {
          const auto action = t.stream->consume(t.stream->context, static_cast<const char*>(e->data), e->data_len);
          t.complete = action == HttpBodyAction::Complete;
          t.invalid = action == HttpBodyAction::Reject;
        }
      } else t.result->body.append(static_cast<const char*>(e->data), e->data_len);
    }
  }
  if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value) {
    if (!strcasecmp(e->header_key, "Date")) headerValue(t.result->date, e->header_value, 64);
    if (t.stream && !strcasecmp(e->header_key, "ETag")) headerValue(t.result->etag, e->header_value, 95);
    if (t.stream && !strcasecmp(e->header_key, "Last-Modified")) headerValue(t.result->lastModified, e->header_value, 39);
    if (!strcasecmp(e->header_key, "Location")) t.result->location.assign(e->header_value, strnlen(e->header_value, 256));
    if (!strcasecmp(e->header_key, "Retry-After")) {
      const std::string value(e->header_value);
      if (!value.empty() && value.size() <= 10 &&
          std::all_of(value.begin(), value.end(), [](char c){ return c >= '0' && c <= '9'; }))
        t.result->retryAfter = static_cast<uint32_t>(std::min<unsigned long>(86400, strtoul(value.c_str(), nullptr, 10)));
    }
    if (!strcasecmp(e->header_key, "Content-Encoding") && strcasecmp(e->header_value, "identity")) t.invalid = true;
  }
  // perform() may consume many ready chunks before returning. Interrupt from
  // the owning callback without freeing or re-entering the client.
  if (!t.interrupted && (t.complete || t.invalid || t.cancel.requested() || esp_timer_get_time() >= t.deadline)) {
    const int fd = esp_http_client_get_socket(e->client);
    if (fd >= 0) { shutdown(fd, SHUT_RDWR); t.interrupted = true; }
  }
  return t.invalid || t.interrupted ? ESP_FAIL : ESP_OK;
}
HttpResponse request(const std::string& host, const std::string& path, uint32_t budgetMs,
                     operation::Cancel cancel, const HttpStream* stream,
                     const char* referer = "https://www.weather.com.cn/") {
  HttpResponse result;
  result.cancelled = cancel.requested();
  if (result.cancelled || budgetMs < 100) return result;
  const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(budgetMs) * 1000;
  std::string address;
  if (!resolve(host, deadline, cancel, address)) {
    result.cancelled = cancel.requested(); return result;
  }
  // Avoid ESP-TLS's blocking getaddrinfo. Keep original Host, SNI and identity.
  const std::string url = "https://" + address + path;
  Transfer transfer{&result, cancel, deadline, stream};
  esp_http_client_config_t cfg{};
  cfg.url = url.c_str(); cfg.common_name = host.c_str();
  cfg.timeout_ms = 50; cfg.is_async = true;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.disable_auto_redirect = true;
  cfg.event_handler = event; cfg.user_data = &transfer;
  cfg.buffer_size = 1024; cfg.buffer_size_tx = 512;
  auto client = esp_http_client_init(&cfg);
  if (!client) return result;
  esp_http_client_set_header(client, "Host", host.c_str());
  if (!stream && referer) esp_http_client_set_header(client, "Referer", referer);
  if (stream && stream->ifNoneMatch && *stream->ifNoneMatch)
    esp_http_client_set_header(client, "If-None-Match", stream->ifNoneMatch);
  if (stream && stream->ifModifiedSince && *stream->ifModifiedSince)
    esp_http_client_set_header(client, "If-Modified-Since", stream->ifModifiedSince);
  esp_http_client_set_header(client, "User-Agent", "ESP32-EPD29/4");
  esp_http_client_set_header(client, "Accept-Encoding", "identity");
  while (!cancel.requested() && !transfer.invalid && esp_timer_get_time() < deadline) {
    const auto err = esp_http_client_perform(client);
    if (err == ESP_OK || transfer.complete) {
      result.status = esp_http_client_get_status_code(client);
      result.transportOk = !transfer.invalid && esp_timer_get_time() < deadline &&
          (stream ? (transfer.complete || (err == ESP_OK && result.status == 304))
                  : (!transfer.interrupted && !result.body.empty()));
      break;
    }
    if (err != ESP_ERR_HTTP_EAGAIN && err != ESP_ERR_HTTP_CONNECTING) break;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  result.cancelled = cancel.requested();
  if (result.cancelled) result.transportOk = false;
  // Only the owning task cleans up; SDK cancel_request would reconnect.
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  return result;
}
}  // namespace

HttpResponse httpsGet(const std::string& host, const std::string& path, uint32_t budgetMs, operation::Cancel cancel) {
  if (host != "wgeo.weather.com.cn" && host != "toy1.weather.com.cn" && host != "d1.weather.com.cn") return {};
  return request(host, path, budgetMs, cancel, nullptr);
}
HttpResponse httpsNewsGet(uint32_t budgetMs, const HttpStream& stream, operation::Cancel cancel) {
  if (!stream.consume) return {};
  return request("www.chinanews.com.cn", "/rss/importnews.xml", std::min<uint32_t>(4000, budgetMs), cancel, &stream);
}
static bool stockHost(const std::string& host) { return host == "qt.gtimg.cn" || host == "web.ifzq.gtimg.cn"; }
HttpResponse httpsStockGet(const std::string& host, const std::string& path, uint32_t budgetMs,
                           operation::Cancel cancel) {
  if (!stockHost(host)) return {};
  return request(host, path, budgetMs, cancel, nullptr, nullptr);
}
HttpResponse httpsStockStream(const std::string& host, const std::string& path, uint32_t budgetMs,
                              const HttpStream& stream, operation::Cancel cancel) {
  if (!stockHost(host) || !stream.consume) return {};
  return request(host, path, budgetMs, cancel, &stream);
}
