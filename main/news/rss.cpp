#include "news/rss.h"
#include <cstdio>
#include <cstring>

namespace news {
namespace {
bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && space(s[a])) ++a;
  while (b > a && space(s[b - 1])) --b;
  return s.substr(a, b - a);
}
bool utf8(unsigned code, std::string& out) {
  if (!code || code > 0xffff || (code >= 0xd800 && code <= 0xdfff)) return false;
  if (code < 0x80) out += static_cast<char>(code);
  else if (code < 0x800) {
    out += static_cast<char>(0xc0 | (code >> 6)); out += static_cast<char>(0x80 | (code & 63));
  } else {
    out += static_cast<char>(0xe0 | (code >> 12)); out += static_cast<char>(0x80 | ((code >> 6) & 63));
    out += static_cast<char>(0x80 | (code & 63));
  }
  return true;
}
bool entities(const std::string& in, std::string& out) {
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] != '&') { out += in[i]; continue; }
    const size_t end = in.find(';', i + 1);
    if (end == std::string::npos || end - i > 10) return false;
    const auto e = in.substr(i + 1, end - i - 1);
    if (e == "amp") out += '&';
    else if (e == "lt") out += '<';
    else if (e == "gt") out += '>';
    else if (e == "quot") out += '"';
    else if (e == "apos") out += '\'';
    else if (!e.empty() && e[0] == '#') {
      const bool hex = e.size() > 1 && e[1] == 'x';
      const size_t start = hex ? 2 : 1;
      if (start == e.size()) return false;
      unsigned code = 0;
      for (size_t n = start; n < e.size(); ++n) {
        const char c = e[n];
        const int digit = c >= '0' && c <= '9' ? c - '0' :
            hex && c >= 'a' && c <= 'f' ? c - 'a' + 10 : hex && c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) return false;
        code = code * (hex ? 16 : 10) + digit;
        if (code > 0xffff) return false;
      }
      if (!utf8(code, out)) return false;
    } else return false;
    i = end;
  }
  return true;
}
// Only whitespace normalization; no rewriting, shortening or broken UTF-8.
bool titleText(const std::string& raw, std::string& out) {
  bool gap = false;
  for (size_t i = 0; i < raw.size();) {
    const auto c = static_cast<unsigned char>(raw[i]);
    if (space(raw[i])) { gap = !out.empty(); ++i; continue; }
    if (c < 0x20 || c == 0x7f || c == '<' || c == '>') return false;
    const size_t n = c < 0x80 ? 1 : c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : 0;
    if (!n || i + n > raw.size()) return false;
    for (size_t k = 1; k < n; ++k) if ((static_cast<unsigned char>(raw[i + k]) & 0xc0) != 0x80) return false;
    if (n == 3 && ((c == 0xe0 && static_cast<unsigned char>(raw[i + 1]) < 0xa0) ||
                  (c == 0xed && static_cast<unsigned char>(raw[i + 1]) >= 0xa0))) return false;
    if (gap) { out += ' '; gap = false; }
    out.append(raw, i, n); i += n;
    if (out.size() >= sizeof(Cache::title)) return false;
  }
  return !out.empty();
}
}  // namespace

bool fresh(uint32_t at, uint32_t now) {
  return at >= 1609459200 && at <= now && now - at <= kMaxAgeSeconds;
}
bool parseDate(const std::string& input, uint32_t& timestamp) {
  const auto text = trim(input);
  char weekday[4]{}, month[4]{}, zone[6]{};
  int d = 0, y = 0, h = 0, m = 0, s = 0, used = 0;
  if (sscanf(text.c_str(), "%3s, %2d %3s %4d %2d:%2d:%2d %5s%n", weekday, &d, month, &y, &h, &m, &s, zone, &used) != 8 ||
      used != static_cast<int>(text.size()) || y < 2021 || y > 2099 || h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59)
    return false;
  constexpr const char* months[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
  constexpr int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  int mo = 0;
  for (int i = 0; i < 12; ++i) if (!strcmp(months[i], month)) mo = i + 1;
  if (!mo || d < 1 || d > days[mo - 1] + (mo == 2 && y % 4 == 0)) return false;
  int offset = 0;
  if (strcmp(zone, "GMT") && strcmp(zone, "UTC")) {
    if (strlen(zone) != 5 || (zone[0] != '+' && zone[0] != '-')) return false;
    for (int i = 1; i < 5; ++i) if (zone[i] < '0' || zone[i] > '9') return false;
    const int zh = (zone[1] - '0') * 10 + zone[2] - '0', zm = (zone[3] - '0') * 10 + zone[4] - '0';
    if (zh > 23 || zm > 59) return false;
    offset = (zh * 60 + zm) * 60 * (zone[0] == '+' ? 1 : -1);
  }
  y -= mo <= 2;
  const int era = y / 400, yo = y - era * 400;
  const int dy = (153 * (mo > 2 ? mo - 3 : mo + 9) + 2) / 5 + d - 1;
  const int64_t count = era * 146097 + yo * 365 + yo / 4 - yo / 100 + dy - 719468;
  timestamp = static_cast<uint32_t>(count * 86400 + h * 3600 + m * 60 + s - offset);
  return true;
}

bool Rss::item() const {
  return depth_ >= 3 && stack_[0] == "rss" && stack_[1] == "channel" && stack_[2] == "item";
}
std::string* Rss::field() {
  if (!item() || depth_ != 4 || badItem_) return nullptr;
  if (stack_[3] == "title") return &title_;
  if (stack_[3] == "pubDate") return &date_;
  return nullptr;
}
void Rss::append(char c, bool literal) {
  auto* dest = field();
  if (!dest) return;
  if (raw_.size() + dest->size() >= (stack_[3] == "title" ? 768U : 64U)) { badItem_ = true; raw_.clear(); return; }
  (literal ? *dest : raw_) += c;
}
void Rss::flush() {
  if (auto* dest = field(); dest && !entities(raw_, *dest)) badItem_ = true;
  raw_.clear();
}
void Rss::close() {
  if (depth_ == 3 && item() && !badItem_ && titleSeen_ && dateSeen_) {
    std::string title;
    uint32_t at = 0;
    if (titleText(title_, title) && parseDate(date_, at) && fresh(at, now_) && fits_(std::string(kPrefix) + title)) {
      selected_ = title; published_ = at;
    }
  }
  --depth_;
}
void Rss::tag() {
  std::string body = trim(token_.substr(1, token_.size() - 2));
  if (body.empty() || body[0] == '!' || body[0] == '?') { bad_ = true; return; }
  if (body[0] == '/') {
    body = trim(body.substr(1));
    if (!depth_ || stack_[depth_ - 1] != body) { bad_ = true; return; }
    close(); return;
  }
  const bool empty = body.back() == '/';
  if (empty) body = trim(body.substr(0, body.size() - 1));
  size_t end = 0;
  while (end < body.size() && !space(body[end])) ++end;
  const std::string name = body.substr(0, end);
  if (name.empty() || depth_ == stack_.size()) { bad_ = true; return; }
  for (char c : name) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == ':' || c == '-' || c == '_')) { bad_ = true; return; }
  if (!depth_) {
    if (root_ || name != "rss") { bad_ = true; return; }
    root_ = true;
  }
  if (field()) badItem_ = true;  // nested markup is not a plain headline/date
  stack_[depth_++] = name;
  if (depth_ == 3 && item()) { title_.clear(); date_.clear(); badItem_ = titleSeen_ = dateSeen_ = false; }
  if (depth_ == 4 && item()) {
    if (name == "title") { if (titleSeen_) badItem_ = true; titleSeen_ = true; }
    if (name == "pubDate") { if (dateSeen_) badItem_ = true; dateSeen_ = true; }
  }
  if (empty) close();
}
HttpBodyAction Rss::consume(const char* data, size_t length) {
  if (bad_ || received_ + length > 32768) return HttpBodyAction::Reject;
  received_ += length;
  for (size_t i = 0; i < length && selected_.empty() && !bad_; ++i) {
    const char c = data[i];
    if (mode_ == Mode::Text) {
      if (c == '<') { flush(); token_ = "<"; mode_ = Mode::Tag; quote_ = 0; }
      else append(c);
    } else if (mode_ == Mode::Tag) {
      token_ += c;
      if (token_ == "<?") { mode_ = Mode::Pi; tail_.clear(); }
      else if (token_ == "<!--") { mode_ = Mode::Comment; tail_.clear(); }
      else if (token_ == "<![CDATA[") { mode_ = Mode::Cdata; tail_.clear(); }
      else if (token_.size() > 256) bad_ = true;
      else if (quote_) { if (c == quote_) quote_ = 0; }
      else if (c == '"' || c == '\'') quote_ = c;
      else if (c == '>') { tag(); mode_ = Mode::Text; }
    } else {
      tail_ += c;
      const char* ending = mode_ == Mode::Pi ? "?>" : mode_ == Mode::Comment ? "-->" : "]]>";
      const size_t n = strlen(ending);
      if (tail_.size() > n) { if (mode_ == Mode::Cdata) append(tail_[0], true); tail_.erase(0, 1); }
      if (tail_ == ending) { mode_ = Mode::Text; tail_.clear(); }
    }
  }
  return bad_ ? HttpBodyAction::Reject : !selected_.empty() ? HttpBodyAction::Complete : HttpBodyAction::Continue;
}
}  // namespace news
