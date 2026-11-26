#include "calendar/cn_calendar.h"

#include <cstdio>

#include "weather/weather_parse.h"

namespace cal {
namespace {

constexpr int32_t kChinaOffset = 8 * 3600;

// 21st-century constants of the 寿星 formula, term order 小寒..冬至.
constexpr double kTermC[24] = {5.4055, 20.12,  3.87,   18.73,  5.63,  20.646, 4.81,   20.1,
                               5.52,   21.04,  5.678,  21.37,  7.108, 22.83,  7.5,    23.13,
                               7.646,  23.042, 8.318,  23.438, 7.438, 22.36,  7.18,   21.94};
const char* const kTermNames[24] = {"小寒", "大寒", "立春", "雨水", "惊蛰", "春分", "清明", "谷雨",
                                    "立夏", "小满", "芒种", "夏至", "小暑", "大暑", "立秋", "处暑",
                                    "白露", "秋分", "寒露", "霜降", "立冬", "小雪", "大雪", "冬至"};

struct Correction { int year, index, delta; };
// Years in 2001..2099 where the formula is one day off.
constexpr Correction kCorrections[] = {
    {2008, 9, 1}, {2016, 12, 1}, {2002, 14, 1}, {2089, 19, 1}, {2089, 20, 1},
    {2021, 23, -1}, {2019, 0, -1}, {2082, 1, 1}, {2026, 3, -1}, {2084, 5, 1}};

bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

}  // namespace

int32_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + static_cast<unsigned>(d) - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

Date civilFromDays(int32_t z) {
  z += 719468;
  const int era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int y = static_cast<int>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  Date out;
  out.day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  out.month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  out.year = y + (out.month <= 2);
  const int32_t days = z - 719468;
  out.weekday = static_cast<int>(((days % 7) + 7 + 4) % 7);  // 1970-01-01 was a Thursday
  return out;
}

Date localDate(uint32_t epoch) {
  return civilFromDays(static_cast<int32_t>((static_cast<int64_t>(epoch) + kChinaOffset) / 86400));
}

uint32_t nextLocalMidnight(uint32_t epoch) {
  const int64_t local = static_cast<int64_t>(epoch) + kChinaOffset;
  return static_cast<uint32_t>((local / 86400 + 1) * 86400 - kChinaOffset);
}

int daysInMonth(int y, int m) {
  static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m < 1 || m > 12) return 0;
  return m == 2 && leap(y) ? 29 : days[m - 1];
}

std::string isoDate(const Date& d) {
  char text[16];
  snprintf(text, sizeof(text), "%04d-%02d-%02d", d.year, d.month, d.day);
  return text;
}

int solarTermDay(int year, int index) {
  if (year < 2001 || year > 2099 || index < 0 || index > 23) return 0;
  const int y = year % 100;
  // January/February terms use the previous year's leap count.
  const int leaps = index < 4 ? (y - 1) / 4 : y / 4;
  int day = static_cast<int>(y * 0.2422 + kTermC[index]) - leaps;
  for (const auto& c : kCorrections)
    if (c.year == year && c.index == index) day += c.delta;
  return day;
}

const char* solarTermName(int index) { return index >= 0 && index < 24 ? kTermNames[index] : nullptr; }

const char* solarTermOn(const Date& d) {
  for (int i = (d.month - 1) * 2; i < d.month * 2; ++i)
    if (solarTermDay(d.year, i) == d.day) return kTermNames[i];
  return nullptr;
}

const char* festivalOn(const Date& d) {
  if (d.month == 1 && d.day == 1) return "元旦";
  if (d.month == 5 && d.day == 1) return "劳动节";
  if (d.month == 10 && d.day == 1) return "国庆节";
  if (d.month == 4 && solarTermDay(d.year, 6) == d.day) return "清明";
  weather::LunarParts p;
  if (!weather::lunarParts(isoDate(d), p)) return nullptr;
  if (!p.leap) {
    if (p.month == 1 && p.day == 1) return "春节";
    if (p.month == 1 && p.day == 15) return "元宵节";
    if (p.month == 5 && p.day == 5) return "端午节";
    if (p.month == 7 && p.day == 7) return "七夕";
    if (p.month == 8 && p.day == 15) return "中秋节";
    if (p.month == 9 && p.day == 9) return "重阳节";
  }
  // 除夕: the day before lunar New Year (腊月廿九 in short years).
  const Date next = civilFromDays(daysFromCivil(d.year, d.month, d.day) + 1);
  weather::LunarParts n;
  if (weather::lunarParts(isoDate(next), n) && n.month == 1 && n.day == 1 && !n.leap) return "除夕";
  return nullptr;
}

Festival nextFestival(const Date& today) {
  const int32_t start = daysFromCivil(today.year, today.month, today.day);
  for (int i = 0; i <= 400; ++i) {
    if (const char* name = festivalOn(civilFromDays(start + i))) return {name, i};
  }
  return {};
}

}  // namespace cal
