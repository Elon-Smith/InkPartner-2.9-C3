#include "news/news.h"
#include "news/rss.h"
#include <cstring>

namespace news {
namespace {
template<size_t N> bool terminated(const char (&s)[N]) { return memchr(s, 0, N) != nullptr; }
template<size_t N> void copy(char (&out)[N], const std::string& in) {
  if (in.size() < N) memcpy(out, in.c_str(), in.size() + 1);
}
HttpBodyAction consume(void* ctx, const char* data, size_t length) {
  return static_cast<Rss*>(ctx)->consume(data, length);
}
}
std::string message(const Cache& cache, uint32_t now, Fits fits) {
  if (!fresh(cache.publishedAt, now) || !terminated(cache.title) || !cache.title[0]) return {};
  const std::string text = std::string(kPrefix) + cache.title;
  return fits(text) ? text : std::string{};
}
Result fetch(Cache& cache, uint32_t now, Fits fits, operation::Cancel cancel) {
  if (cancel.requested()) return Result::Cancelled;
  const bool usable = !message(cache, now, fits).empty();
  Rss parser(now, fits);
  HttpStream stream{consume, &parser};
  if (usable && terminated(cache.etag)) stream.ifNoneMatch = cache.etag;
  if (usable && terminated(cache.lastModified)) stream.ifModifiedSince = cache.lastModified;
  const auto response = httpsNewsGet(kBudgetMs, stream, cancel);
  if (response.cancelled || cancel.requested()) return Result::Cancelled;
  if (!response.transportOk) return Result::Failed;
  if (response.status == 304) return usable ? Result::NotModified : Result::Failed;
  if (response.status != 200 || parser.title().empty()) return Result::Failed;
  Cache next{};
  copy(next.title, parser.title()); copy(next.etag, response.etag); copy(next.lastModified, response.lastModified);
  next.publishedAt = parser.publishedAt();
  cache = next;
  return Result::Updated;
}
}  // namespace news
