#pragma once
#include <cstdint>
#include <string>
#include "net/cancel.h"

namespace news {
constexpr uint32_t kBudgetMs = 4000;
constexpr uint32_t kMaxAgeSeconds = 24 * 3600;
constexpr const char* kPrefix = "中新：";
// Plain data in the checksummed RTC slot; no Flash writes or constructors.
struct Cache {
  char title[192];
  char etag[96];
  char lastModified[40];
  uint32_t publishedAt;
};
struct Fits {
  bool (*check)(void*, const std::string&) = nullptr;
  void* context = nullptr;
  bool operator()(const std::string& text) const { return check && check(context, text); }
};
enum class Result { Updated, NotModified, Failed, Cancelled };
// One request, retaining the existing cache on any failure/cancellation.
Result fetch(Cache& cache, uint32_t now, Fits fits, operation::Cancel cancel = {});
// Empty means use the weather summary. A 304 never renews publishedAt.
std::string message(const Cache& cache, uint32_t now, Fits fits);
bool parseDate(const std::string& text, uint32_t& timestamp);
bool fresh(uint32_t publishedAt, uint32_t now);
}  // namespace news
