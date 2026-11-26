#include <cctype>
#include <cstdlib>
#include <cstring>

#include "calendar/cn_calendar.h"
#include "stock/stock.h"

namespace stock {
namespace {

bool digits(const std::string& s, size_t from, size_t count) {
  if (s.size() < from + count) return false;
  for (size_t i = from; i < from + count; ++i)
    if (s[i] < '0' || s[i] > '9') return false;
  return true;
}

// Decimal as served: optional sign, digits, optional fraction.
bool decimal(const std::string& s, double& out) {
  if (s.empty() || s.size() > 20) return false;
  size_t i = s[0] == '-' || s[0] == '+' ? 1 : 0;
  bool any = false, dot = false;
  for (; i < s.size(); ++i) {
    if (s[i] == '.' && !dot) dot = true;
    else if (s[i] >= '0' && s[i] <= '9') any = true;
    else return false;
  }
  if (!any) return false;
  out = strtod(s.c_str(), nullptr);
  return true;
}

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t start = 0;
  for (size_t i = 0; i <= s.size(); ++i)
    if (i == s.size() || s[i] == sep) { out.push_back(s.substr(start, i - start)); start = i + 1; }
  return out;
}

constexpr int32_t kChinaOffset = 8 * 3600;
constexpr int kSlots[] = {571, 586, 601, 616, 631, 646, 661, 676, 691,
                          781, 796, 811, 826, 841, 856, 871, 886, 902};

}  // namespace

bool validCode(const std::string& code) {
  if (code.size() != 8 || !digits(code, 2, 6)) return false;
  const std::string market = code.substr(0, 2);
  return market == "sh" || market == "sz" || market == "bj";
}

bool parseCodes(const std::string& text, std::vector<std::string>& out) {
  std::vector<std::string> codes;
  std::string token;
  if (text.size() > 96) return false;
  for (size_t i = 0; i <= text.size(); ++i) {
    const char c = i < text.size() ? text[i] : ',';
    if (c == ',' || c == ' ' || c == ';' || c == '\t' || c == '\n') {
      if (token.empty()) continue;
      if (!validCode(token)) return false;
      bool seen = false;
      for (const auto& existing : codes) seen = seen || existing == token;
      if (!seen) codes.push_back(token);
      token.clear();
    } else {
      token += static_cast<char>(tolower(static_cast<unsigned char>(c)));
      if (token.size() > 8) return false;
    }
  }
  if (codes.empty() || codes.size() > kMaxCodes) return false;
  out = codes;
  return true;
}

std::string joinCodes(const std::vector<std::string>& codes) {
  std::string out;
  for (const auto& c : codes) { if (!out.empty()) out += ','; out += c; }
  return out;
}

bool parseQuotes(const std::string& body, std::vector<Quote>& out) {
  std::vector<Quote> quotes;
  size_t pos = 0;
  while ((pos = body.find("v_", pos)) != std::string::npos) {
    const size_t eq = body.find("=\"", pos);
    const size_t end = eq == std::string::npos ? eq : body.find('"', eq + 2);
    if (eq == std::string::npos || end == std::string::npos) break;
    const std::string code = body.substr(pos + 2, eq - pos - 2);
    const auto f = split(body.substr(eq + 2, end - eq - 2), '~');
    pos = end + 1;
    if (!validCode(code) || f.size() < 38) continue;  // "v_pv_none_match" etc.
    Quote q;
    q.code = code;
    q.name = f[1];
    q.price = f[3]; q.prevClose = f[4];
    q.stamp = f[30]; q.change = f[31]; q.changePercent = f[32];
    q.high = f[33]; q.low = f[34];
    double amount = 0, change = 0, percent = 0;
    if (q.name.empty() || q.name.size() > 24 || !decimal(q.price, q.priceValue) ||
        !decimal(q.prevClose, q.prevCloseValue) || !decimal(q.change, change) ||
        !decimal(q.changePercent, percent) || !digits(q.stamp, 0, 14) || q.stamp.size() != 14)
      continue;
    if (decimal(f[37], amount)) q.amountWan = amount;
    if (q.priceValue <= 0) continue;
    quotes.push_back(q);
  }
  if (quotes.empty()) return false;
  out = quotes;
  return true;
}

int sessionIndex(int hhmm) {
  const int h = hhmm / 100, m = hhmm % 100;
  if (h > 23 || m > 59) return -1;
  const int minute = h * 60 + m;
  if (minute >= 570 && minute <= 690) return minute - 570;
  if (minute == 780) return 120;
  if (minute >= 781 && minute <= 900) return 121 + minute - 781;
  return -1;
}

bool MinuteParser::match(char c, const char* pattern) {
  if (c == pattern[matched_]) {
    if (!pattern[++matched_]) { matched_ = 0; return true; }
  } else {
    matched_ = c == pattern[0] ? 1 : 0;
  }
  return false;
}

bool MinuteParser::finishItem() {
  // "0930 3490.14 4730979 5408591854.20"
  item_[length_] = '\0';
  if (length_ < 6 || item_[4] != ' ') return false;
  for (int i = 0; i < 4; ++i) if (item_[i] < '0' || item_[i] > '9') return false;
  const int index = sessionIndex(atoi(std::string(item_, 4).c_str()));
  char* end = nullptr;
  const double price = strtod(item_ + 5, &end);
  if (end == item_ + 5 || !(price > 0) || price > 1e7) return false;
  if (index >= 0) {
    series_.price[index] = static_cast<float>(price);
    if (index + 1 > series_.count) series_.count = index + 1;
  }
  return ++items_ <= 400;
}

MinuteParser::Action MinuteParser::feed(const char* data, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    const char c = data[i];
    switch (state_) {
      case State::SeekArray:
        if (match(c, "\"data\":[")) state_ = State::InArray;
        break;
      case State::InArray:
        if (c == '"') { state_ = State::InItem; length_ = 0; }
        else if (c == ']') state_ = State::SeekDate;
        else if (c != ',' && c != ' ') state_ = State::Failed;
        break;
      case State::InItem:
        if (c == '"') state_ = finishItem() ? State::InArray : State::Failed;
        else if (length_ + 1 < sizeof(item_)) item_[length_++] = c;
        else state_ = State::Failed;
        break;
      case State::SeekDate:
        if (match(c, "\"date\":\"")) { state_ = State::InDate; series_.date.clear(); }
        break;
      case State::InDate:
        if (c == '"') state_ = series_.date.size() == 8 ? State::Done : State::Failed;
        else if (c >= '0' && c <= '9' && series_.date.size() < 8) series_.date += c;
        else state_ = State::Failed;
        break;
      case State::Done: return Action::Complete;
      case State::Failed: return Action::Reject;
    }
    if (state_ == State::Done) return Action::Complete;
    if (state_ == State::Failed) return Action::Reject;
  }
  return Action::Continue;
}

bool tradingWeekday(uint32_t now) {
  const int wd = cal::localDate(now).weekday;
  return wd >= 1 && wd <= 5;
}

bool marketClosedToday(const std::string& stamp, uint32_t now) {
  if (stamp.size() < 8 || !tradingWeekday(now)) return false;
  const int64_t local = static_cast<int64_t>(now) + kChinaOffset;
  if (local % 86400 < 571 * 60) return false;  // before the first slot the date is yesterday's
  const std::string today = cal::isoDate(cal::localDate(now));
  const std::string compact = today.substr(0, 4) + today.substr(5, 2) + today.substr(8, 2);
  return stamp.compare(0, 8, compact) != 0;
}

uint32_t nextRefresh(uint32_t now, bool closedToday) {
  const int64_t local = static_cast<int64_t>(now) + kChinaOffset;
  int64_t day = local / 86400;
  const int minute = static_cast<int>(local % 86400 / 60);
  auto weekday = [](int64_t d) { return static_cast<int>(((d % 7) + 7 + 4) % 7); };
  auto at = [](int64_t d, int slot) { return static_cast<uint32_t>(d * 86400 + slot * 60 - kChinaOffset); };
  const int wd = weekday(day);
  if (!closedToday && wd >= 1 && wd <= 5)
    for (int slot : kSlots) if (slot > minute) return at(day, slot);
  do ++day; while (weekday(day) == 0 || weekday(day) == 6);
  return at(day, kSlots[0]);
}

}  // namespace stock
