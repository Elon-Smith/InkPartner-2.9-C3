#pragma once
// A-share quotes from Tencent's keyless endpoints (UTF-8 quote list and the
// intraday minute series), and the trading-session refresh schedule.
// Like weather.com.cn these are website feeds, not a stable API contract:
// parsing is strict and any failure keeps the previous picture.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "net/cancel.h"
#include "weather/weather_parse.h"

namespace stock {

constexpr size_t kMaxCodes = 5;
constexpr int kSessionMinutes = 241;  // 09:30..11:30 and 13:01..15:00

// "sh600519", "sz000001", "bj430047": lower-case market prefix + six digits.
bool validCode(const std::string& code);
// Comma / space separated list, case-insensitive. Rejects invalid entries,
// removes duplicates, keeps order; empty input or more than kMaxCodes fails.
bool parseCodes(const std::string& text, std::vector<std::string>& out);
std::string joinCodes(const std::vector<std::string>& codes);  // "sh000001,sh600519"

struct Quote {
  std::string code, name;
  std::string price, prevClose, high, low, change, changePercent;  // as served, e.g. "-0.65"
  double priceValue = 0, prevCloseValue = 0;
  double amountWan = 0;  // turnover in 10k CNY
  std::string stamp;     // "20261126120557" (local exchange time)
  bool up() const { return !change.empty() && change[0] != '-' && change != "0.00"; }
};
// Parses `v_sh600519="1~贵州茅台~600519~..."` lines; out keeps response order.
bool parseQuotes(const std::string& body, std::vector<Quote>& out);

struct Series {
  std::string date;           // "20261126"
  int count = 0;              // highest filled index + 1
  float price[kSessionMinutes]{};  // 0: no trade at that minute
};
// Session index of an "HHMM" minute (09:30 = 0, 11:30 = 120, 13:01 = 121,
// 15:00 = 240), or -1 outside the sessions. 13:00 folds into 11:30.
int sessionIndex(int hhmm);

// Streaming parser for appstock/app/minute/query: reads the minute array and
// its date, then reports completion so the transfer can close early.
class MinuteParser {
 public:
  enum class Action { Continue, Complete, Reject };
  Action feed(const char* data, size_t size);
  const Series& series() const { return series_; }
  bool complete() const { return state_ == State::Done; }

 private:
  enum class State { SeekArray, InArray, InItem, SeekDate, InDate, Done, Failed };
  bool match(char c, const char* pattern);
  bool finishItem();
  State state_ = State::SeekArray;
  size_t matched_ = 0;
  char item_[48]{};
  size_t length_ = 0;
  int items_ = 0;
  Series series_;
};

// Refresh slots on weekdays: 09:31 and every 15 minutes to 11:31, 13:01 to
// 14:46, then 15:02 for the close. Returns the first slot after `now`; with
// `closedToday` (a weekday holiday: the quote date is not today) or after the
// last slot, the next weekday's 09:31. Exchange holidays are found this way,
// at the cost of one request per holiday.
uint32_t nextRefresh(uint32_t now, bool closedToday);
// The quote stamp is from an earlier day while today's session should be open.
bool marketClosedToday(const std::string& stamp, uint32_t now);
bool tradingWeekday(uint32_t now);

struct Result {
  bool ok = false;
  bool cancelled = false;
  weather::Failure failure = weather::Failure::Transient;
  std::vector<Quote> quotes;
  std::vector<Series> series;  // one per quote when requested; count 0 = missing
  uint32_t serverTime = 0;     // HTTP Date of the quote response
};
// Quotes for `codes`, plus the minute series of the first `seriesCount` codes.
Result fetch(const std::vector<std::string>& codes, size_t seriesCount, uint32_t budgetMs,
             operation::Cancel cancel = {});

}  // namespace stock
