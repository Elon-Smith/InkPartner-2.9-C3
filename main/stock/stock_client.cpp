// Network side of the stock pages: one quote request for every code, then the
// minute series per code. A missing series only drops that chart/sparkline.
#include "esp_timer.h"
#include "net/http_date.h"
#include "net/https.h"
#include "stock/stock.h"

namespace stock {
namespace {

uint32_t remainingMs(int64_t deadline) {
  const int64_t left = (deadline - esp_timer_get_time()) / 1000;
  return left > 0 ? static_cast<uint32_t>(left) : 0;
}

HttpBodyAction consume(void* context, const char* data, size_t size) {
  switch (static_cast<MinuteParser*>(context)->feed(data, size)) {
    case MinuteParser::Action::Complete: return HttpBodyAction::Complete;
    case MinuteParser::Action::Reject: return HttpBodyAction::Reject;
    default: return HttpBodyAction::Continue;
  }
}

}  // namespace

Result fetch(const std::vector<std::string>& codes, size_t seriesCount, uint32_t budgetMs,
             operation::Cancel cancel) {
  Result r;
  if (codes.empty() || codes.size() > kMaxCodes) { r.failure = weather::Failure::Configuration; return r; }
  const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(budgetMs) * 1000;
  const auto quote = httpsStockGet("qt.gtimg.cn", "/utf8/q=" + joinCodes(codes), remainingMs(deadline) / 2, cancel);
  r.cancelled = quote.cancelled;
  if (r.cancelled) return r;
  if (quote.status == 429 || quote.status == 403) {
    r.failure = weather::Failure::RateLimited;
    return r;
  }
  if (!quote.transportOk || quote.status != 200 || !parseQuotes(quote.body, r.quotes)) return r;
  parseHttpDate(quote.date, r.serverTime);
  if (seriesCount > r.quotes.size()) seriesCount = r.quotes.size();
  r.series.resize(r.quotes.size());
  for (size_t i = 0; i < seriesCount; ++i) {
    const uint32_t left = remainingMs(deadline);
    if (left < 1500) break;
    // Leave time for the remaining requests: an equal share each.
    const uint32_t share = left / static_cast<uint32_t>(seriesCount - i);
    MinuteParser parser;
    HttpStream stream;
    stream.consume = consume;
    stream.context = &parser;
    const auto minute = httpsStockStream("web.ifzq.gtimg.cn", "/appstock/app/minute/query?code=" + r.quotes[i].code,
                                         share, stream, cancel);
    if (minute.cancelled) { r.cancelled = true; return r; }
    if (minute.transportOk && parser.complete()) r.series[i] = parser.series();
  }
  r.ok = true;
  r.failure = weather::Failure::None;
  return r;
}

}  // namespace stock
