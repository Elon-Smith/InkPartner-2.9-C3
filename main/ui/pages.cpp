#include "ui/pages.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "weather/weather_parse.h"

namespace ui {
namespace {

using epd::Canvas;
using epd::Font;

void text(Canvas& c, int row, int col, const std::string& s) {
  c.drawText(static_cast<int16_t>(row), static_cast<int16_t>(col), s.c_str());
}
int width(Canvas& c, const std::string& s) { return c.measureText(s.c_str()); }
void centered(Canvas& c, int row, int left, int right, const std::string& s) {
  const int w = width(c, s);
  text(c, row, left + (right - left + 1 - w) / 2, s);
}
void rightAligned(Canvas& c, int row, int right, const std::string& s) { text(c, row, right - width(c, s) + 1, s); }

// pixel at (row, col), black or white
void dot(Canvas& c, int row, int col, bool black = true) {
  if (row < 0 || row >= epd::kWidth || col < 0 || col >= epd::kHeight) return;
  uint8_t& byte = c.buffer()[col * 16 + row / 8];
  const uint8_t bit = static_cast<uint8_t>(0x80 >> (row % 8));
  byte = black ? static_cast<uint8_t>(byte & ~bit) : static_cast<uint8_t>(byte | bit);
}
void fill(Canvas& c, int row0, int row1, int col0, int col1, bool black) {  // inclusive
  for (int r = row0; r <= row1; ++r) for (int col = col0; col <= col1; ++col) dot(c, r, col, black);
}
void frame(Canvas& c, int row0, int row1, int col0, int col1) {
  for (int col = col0; col <= col1; ++col) { dot(c, row0, col); dot(c, row1, col); }
  for (int r = row0; r <= row1; ++r) { dot(c, r, col0); dot(c, r, col1); }
}
void line(Canvas& c, int r0, int c0, int r1, int c1) {
  const int dr = std::abs(r1 - r0), dc = std::abs(c1 - c0);
  const int sr = r0 < r1 ? 1 : -1, sc = c0 < c1 ? 1 : -1;
  int err = dc - dr;
  for (;;) {
    dot(c, r0, c0);
    if (r0 == r1 && c0 == c1) break;
    const int e2 = 2 * err;
    if (e2 > -dr) { err -= dr; c0 += sc; }
    if (e2 < dc) { err += dc; r0 += sr; }
  }
}
// Inverts the drawn text area: black box, white text.
void invertBox(Canvas& c, int row0, int row1, int col0, int col1) {
  c.invert(row0, row1 + 1, col0, col1 + 1);
}

std::string utf8Prefix(const std::string& s, size_t chars) {
  size_t i = 0, n = 0;
  while (i < s.size() && n < chars) {
    const unsigned char b = static_cast<unsigned char>(s[i]);
    i += b < 0x80 ? 1 : (b & 0xe0) == 0xc0 ? 2 : (b & 0xf0) == 0xe0 ? 3 : 4;
    ++n;
  }
  return s.substr(0, i);
}

std::string number(int v) { return std::to_string(v); }

// "12:05" from "20261126120557"
std::string stampTime(const std::string& stamp) {
  return stamp.size() >= 12 ? stamp.substr(8, 2) + ":" + stamp.substr(10, 2) : "";
}
std::string stampDate(const std::string& stamp) {
  return stamp.size() >= 8 ? stamp.substr(4, 2) + "-" + stamp.substr(6, 2) : "";
}

const char* marketState(const std::string& stamp, uint32_t now) {
  if (!stock::tradingWeekday(now) || stock::marketClosedToday(stamp, now)) return "休市";
  const int minute = static_cast<int>((static_cast<int64_t>(now) + 8 * 3600) % 86400 / 60);
  if (minute < 570) return "未开盘";
  if (minute > 690 && minute < 780) return "午间休市";
  if (minute > 900) return "已收盘";
  return "交易中";
}

std::string turnover(double wan) {
  char buf[24];
  if (wan >= 1e4) snprintf(buf, sizeof(buf), "%.0f亿", wan / 1e4);
  else snprintf(buf, sizeof(buf), "%.0f万", wan);
  return buf;
}

const char* const kWeekdays[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
const char* const kGridHead[] = {"一", "二", "三", "四", "五", "六", "日"};

void notice(Canvas& c, const char* line1, const char* line2) {
  c.clear();
  c.setScale(1);
  c.setFont(Font::Text12);
  centered(c, 44, 0, epd::kHeight - 1, line1);
  centered(c, 70, 0, epd::kHeight - 1, line2);
}

}  // namespace

void drawCalendar(Canvas& c, const cal::Date& today) {
  c.clear();
  c.setScale(1);
  constexpr int kLeft = 0, kRight = 109, kGrid = 113, kCell = 26;

  // Left: today
  c.setFont(Font::Digits32);
  centered(c, 3, kLeft, kRight, number(today.day));
  c.setFont(Font::Text12);
  centered(c, 40, kLeft, kRight, kWeekdays[today.weekday % 7]);
  weather::LunarParts lunar;
  const std::string iso = cal::isoDate(today);
  if (weather::lunarParts(iso, lunar)) {
    centered(c, 56, kLeft, kRight, "农历" + weather::lunarMonthDay(lunar));
    std::string year;
    if (weather::lunarDate(iso, year)) {
      const size_t cut = year.find("年");
      centered(c, 71, kLeft, kRight, cut == std::string::npos ? year : year.substr(0, cut + 3));
    }
  }
  // Solar term: today's, or the next one with its date.
  if (const char* term = cal::solarTermOn(today)) {
    centered(c, 86, kLeft, kRight, std::string("今日") + term);
  } else {
    const int32_t start = cal::daysFromCivil(today.year, today.month, today.day);
    for (int i = 1; i <= 16; ++i) {
      const cal::Date d = cal::civilFromDays(start + i);
      if (const char* term = cal::solarTermOn(d)) {
        centered(c, 86, kLeft, kRight, std::string(term) + " " + number(d.month) + "月" + number(d.day) + "日");
        break;
      }
    }
  }
  const cal::Festival fest = cal::nextFestival(today);
  if (fest.name) {
    const std::string line = fest.days == 0 ? std::string("今天是") + fest.name
                                            : std::string("距") + fest.name + number(fest.days) + "天";
    // White text on a black bar: draw black text, then invert the bar.
    centered(c, 107, kLeft, kRight, line);
    invertBox(c, 104, 122, 4, kRight - 4);
  }
  c.drawYLine(2, 125, kRight + 1);

  // Right: month grid
  text(c, 0, kGrid + 2, number(today.year) + "年" + number(today.month) + "月");
  for (int i = 0; i < 7; ++i) {
    centered(c, 14, kGrid + i * kCell, kGrid + (i + 1) * kCell - 1, kGridHead[i]);
    if (i >= 5) invertBox(c, 13, 26, kGrid + i * kCell + 1, kGrid + (i + 1) * kCell - 2);
  }
  c.drawXLine(kGrid, kGrid + 7 * kCell - 1, 27);
  const int first = (cal::civilFromDays(cal::daysFromCivil(today.year, today.month, 1)).weekday + 6) % 7;  // Monday = 0
  const int days = cal::daysInMonth(today.year, today.month);
  const int rows = (first + days + 6) / 7;
  const int rowHeight = (epd::kWidth - 29) / rows;  // 16..24
  for (int d = 1; d <= days; ++d) {
    const int cell = first + d - 1;
    const int row = 29 + (cell / 7) * rowHeight + (rowHeight - 14) / 2;
    const int col0 = kGrid + (cell % 7) * kCell;
    centered(c, row + 1, col0, col0 + kCell - 1, number(d));
    cal::Date date{today.year, today.month, d, 0};
    if (cal::festivalOn(date) || cal::solarTermOn(date)) {
      fill(c, row + 13, row + 14, col0 + kCell / 2 - 1, col0 + kCell / 2, true);
    }
    if (d == today.day) invertBox(c, row - 1, row + 15, col0 + 2, col0 + kCell - 3);
  }
}

void drawStockChart(Canvas& c, const stock::Quote& q, const stock::Series& s, uint32_t now) {
  c.clear();
  c.setScale(1);
  c.setFont(Font::Text12);
  constexpr int kPanel = 106;
  text(c, 1, 2, utf8Prefix(q.name, 8));
  text(c, 15, 2, q.code);
  // Price: 32 px digits when they fit the panel, else doubled 12 px.
  c.setFont(Font::Digits32);
  if (width(c, q.price) <= kPanel - 2) {
    text(c, 30, 2, q.price);
  } else {
    c.setFont(Font::Text12);
    c.setScale(2);
    text(c, 34, 2, q.price);
    c.setScale(1);
  }
  c.setFont(Font::Text12);
  const std::string sign = q.up() ? "+" : "";
  const std::string change = sign + q.change + "  " + sign + q.changePercent + "%";
  text(c, 66, 4, change);
  if (q.up()) invertBox(c, 64, 79, 1, 4 + width(c, change) + 2);
  else frame(c, 64, 79, 1, 4 + width(c, change) + 2);
  text(c, 84, 2, "高 " + q.high);
  text(c, 98, 2, "低 " + q.low);
  text(c, 113, 2, "额" + turnover(q.amountWan));
  c.drawYLine(2, 125, kPanel + 1);

  // Chart box: rows 14..126, columns 110..294.
  constexpr int kTop = 15, kBottom = 125, kLeft = 110, kRight = 294;
  text(c, 0, kLeft, stampDate(q.stamp) + " " + stampTime(q.stamp) + " " + marketState(q.stamp, now));
  frame(c, kTop - 1, kBottom + 1, kLeft, kRight);
  const double prev = q.prevCloseValue;
  double span = prev * 0.002;
  for (int i = 0; i < s.count; ++i)
    if (s.price[i] > 0) span = std::fmax(span, std::fabs(s.price[i] - prev));
  span *= 1.08;
  const int mid = (kTop + kBottom) / 2;
  for (int col = kLeft + 2; col < kRight; col += 4) { dot(c, mid, col); dot(c, mid, col + 1); }
  const int noon = kLeft + 1 + 120 * (kRight - kLeft - 2) / 240;
  for (int r = kTop + 1; r < kBottom; r += 3) dot(c, r, noon);
  char label[16];
  snprintf(label, sizeof(label), "+%.2f%%", prev > 0 ? span / prev * 100 : 0.0);
  rightAligned(c, kTop + 1, kRight - 2, label);
  snprintf(label, sizeof(label), "-%.2f%%", prev > 0 ? span / prev * 100 : 0.0);
  rightAligned(c, kBottom - 12, kRight - 2, label);
  int lastRow = -1, lastCol = -1;
  for (int i = 0; i < s.count; ++i) {
    if (!(s.price[i] > 0)) continue;
    const int col = kLeft + 1 + i * (kRight - kLeft - 2) / (stock::kSessionMinutes - 1);
    int row = mid - static_cast<int>(std::lround((s.price[i] - prev) / span * (mid - kTop)));
    if (row < kTop) row = kTop;
    if (row > kBottom) row = kBottom;
    if (lastRow >= 0) line(c, lastRow, lastCol, row, col);
    else dot(c, row, col);
    lastRow = row; lastCol = col;
  }
}

void drawStockList(Canvas& c, const std::vector<stock::Quote>& quotes, const std::vector<stock::Series>& series,
                   uint32_t now) {
  c.clear();
  c.setScale(1);
  c.setFont(Font::Text12);
  if (quotes.empty()) return;
  text(c, 0, 2, "自选 " + stampDate(quotes[0].stamp) + " " + stampTime(quotes[0].stamp) + " " +
                    marketState(quotes[0].stamp, now));
  c.drawXLine(0, epd::kHeight - 1, 13);
  const int n = static_cast<int>(quotes.size() > stock::kMaxCodes ? stock::kMaxCodes : quotes.size());
  int pitch = (epd::kWidth - 15) / n;
  if (pitch > 24) pitch = 24;
  for (int i = 0; i < n; ++i) {
    const auto& q = quotes[static_cast<size_t>(i)];
    const int row = 15 + i * pitch + (pitch - 14) / 2;
    text(c, row + 1, 2, utf8Prefix(q.name, 6));
    rightAligned(c, row + 1, 150, q.price);
    const std::string pct = (q.up() ? "+" : "") + q.changePercent + "%";
    centered(c, row + 1, 156, 209, pct);
    if (q.up()) invertBox(c, row - 1, row + 13, 156, 209);
    else frame(c, row - 1, row + 13, 156, 209);
    // Sparkline, columns 214..293, scaled to its own range and the previous close.
    if (static_cast<size_t>(i) >= series.size()) continue;
    const auto& s = series[static_cast<size_t>(i)];
    double lo = q.prevCloseValue, hi = q.prevCloseValue;
    for (int k = 0; k < s.count; ++k) if (s.price[k] > 0) { lo = std::fmin(lo, s.price[k]); hi = std::fmax(hi, s.price[k]); }
    if (s.count == 0 || hi - lo <= 0) continue;
    constexpr int kLeft = 214, kRight = 293;
    const int top = row - 1, bottom = row + 13;
    const int base = bottom - static_cast<int>(std::lround((q.prevCloseValue - lo) / (hi - lo) * (bottom - top)));
    for (int col = kLeft; col <= kRight; col += 3) dot(c, base, col);
    int lastRow = -1, lastCol = -1;
    for (int k = 0; k < s.count; ++k) {
      if (!(s.price[k] > 0)) continue;
      const int col = kLeft + k * (kRight - kLeft) / (stock::kSessionMinutes - 1);
      const int r = bottom - static_cast<int>(std::lround((s.price[k] - lo) / (hi - lo) * (bottom - top)));
      if (lastRow >= 0) line(c, lastRow, lastCol, r, col);
      lastRow = r; lastCol = col;
    }
  }
}

void drawStockFailed(Canvas& c) { notice(c, "行情暂时获取失败", "检查网络连接或短按按键重试"); }

}  // namespace ui
