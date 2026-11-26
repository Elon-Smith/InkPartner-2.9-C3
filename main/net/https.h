#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include "net/cancel.h"
struct HttpResponse {
  bool transportOk = false;
  bool cancelled = false;
  int status = 0;
  std::string body, date;
  std::string location;  // Location header of a 3xx (not followed), at most 256 bytes
  std::string etag, lastModified;  // bounded validators, news requests only
  uint32_t retryAfter = 0;
};
// Fixed weather.com.cn hosts, CA bundle validation; no credentials or redirects.
HttpResponse httpsGet(const std::string& host, const std::string& path, uint32_t budgetMs,
                      operation::Cancel cancel = {});

enum class HttpBodyAction { Continue, Complete, Reject };
struct HttpStream {
  HttpBodyAction (*consume)(void*, const char*, size_t) = nullptr;
  void* context = nullptr;
  const char* ifNoneMatch = nullptr;
  const char* ifModifiedSince = nullptr;
};
// Fixed Chinanews RSS endpoint, at most 32 KiB; no body accumulation. Complete
// closes the response early after the consumer has a complete usable item.
HttpResponse httpsNewsGet(uint32_t budgetMs, const HttpStream& stream,
                          operation::Cancel cancel = {});
// Fixed Tencent quote hosts (qt.gtimg.cn, web.ifzq.gtimg.cn), no Referer.
// Plain bodies are bounded to 16 KiB, streams to 32 KiB like the news feed.
HttpResponse httpsStockGet(const std::string& host, const std::string& path, uint32_t budgetMs,
                           operation::Cancel cancel = {});
HttpResponse httpsStockStream(const std::string& host, const std::string& path, uint32_t budgetMs,
                              const HttpStream& stream, operation::Cancel cancel = {});
