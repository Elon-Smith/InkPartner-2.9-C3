#include "weather/weather_parse.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace weather {
namespace {
bool present(const char* value) { return value && *value; }
constexpr uint32_t kLunarYears[] = {
    0x0952E, 0x00556, 0x00AB5, 0x055B2, 0x006D2, 0x0CEA5, 0x00725, 0x0064B, 0x0AC97, 0x00CAB,
    0x0055A, 0x06AD6, 0x00B69, 0x17752, 0x00B52, 0x00B25, 0x0DA4B, 0x00A4B, 0x004AB, 0x0A55B,
    0x005AD, 0x00B6A, 0x05B52, 0x00D92, 0x0FD25, 0x00D25, 0x00A55, 0x0B4AD, 0x004B6, 0x005B5,
    0x06DAA, 0x00EC9, 0x11E92, 0x00E92, 0x00D26, 0x0CA56, 0x00A57, 0x004D6, 0x086D5, 0x00755,
    0x00749, 0x06E93, 0x00693, 0x0F52B, 0x0052B, 0x00A5B, 0x0B55A, 0x0056A, 0x00B65, 0x0974A,
    0x00B4A, 0x11A95, 0x00A95, 0x0052D, 0x0CAAD, 0x00AB5, 0x005AA, 0x08BA5, 0x00DA5, 0x00D4A,
    0x07C95, 0x00C96, 0x0F94E, 0x00556, 0x00AB5, 0x0B5B2, 0x006D2, 0x00EA5, 0x08E4A, 0x0068B,
    0x10C97, 0x004AB, 0x0055B, 0x0CAD6, 0x00B6A, 0x00752, 0x09725, 0x00B45, 0x00A8B, 0x0549B};
static_assert(sizeof(kLunarYears) / sizeof(kLunarYears[0]) == 80, "covers 2020-2099");
// Bits 0-12: lunar month lengths in sequence (1 = 30 days); bits 13-16: leap month.

constexpr uint8_t kDaysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

bool leapYear(int year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

bool parseIsoDate(const std::string& iso, int& year, int& month, int& day) {
  if (iso.size() != 10 || iso[4] != '-' || iso[7] != '-') return false;
  for (int i = 0; i < 10; i++)
    if (i != 4 && i != 7 && (iso[i] < '0' || iso[i] > '9')) return false;
  year = atoi(iso.substr(0, 4).c_str());
  month = atoi(iso.substr(5, 2).c_str());
  day = atoi(iso.substr(8, 2).c_str());
  if (year < 2020 || year > 2099 || month < 1 || month > 12 || day < 1) return false;
  int maximum = kDaysInMonth[month - 1];
  if (month == 2 && leapYear(year)) maximum = 29;
  return day <= maximum;
}

const char* const kDigits[] = {"十", "一", "二", "三", "四", "五", "六", "七", "八", "九"};

void appendLunarDay(std::string& out, int day) {
  if (day <= 10) {
    out += "初";
    out += kDigits[day % 10];
  } else if (day < 20) {
    out += "十";
    out += kDigits[day - 10];
  } else if (day == 20) {
    out += "二十";
  } else if (day < 30) {
    out += "廿";
    out += kDigits[day - 20];
  } else {
    out += "三十";
  }
}

}  // namespace

int mapIcon(int code) {
  if (code == 100 || code == 150) return 0;
  if (code >= 101 && code <= 103) return code - 100;
  if (code >= 151 && code <= 153) return code - 150;
  if (code == 104 || code == 154) return 4;
  if (code >= 200 && code <= 213) return code - 195;
  if (code >= 300 && code <= 313) return code - 281;
  if (code >= 314 && code <= 399) return 32;
  if (code >= 400 && code <= 407) return code - 367;
  if (code >= 408 && code <= 499) return 40;
  if (code >= 500 && code <= 504) return code - 459;
  if (code == 507) return 46;
  if (code == 508) return 47;
  if (code >= 509 && code <= 515) return 41;
  if (code == 900) return 48;
  if (code == 901) return 49;
  return 50;
}

uint8_t glyphForIcon(int index) {
  if (index == 0) return 12;
  if (index >= 1 && index <= 3) return 58;
  if (index == 4) return 54;
  if (index >= 5 && index <= 18) return 0;
  if (index >= 19 && index <= 32) return 19;
  if (index >= 33 && index <= 40) return 16;
  if (index >= 41 && index <= 43) return 37;
  return 17;
}

std::string weekday(const std::string& iso) {
  if (iso.size() != 10 || iso[4] != '-' || iso[7] != '-') return "";
  int y = atoi(iso.substr(0, 4).c_str());
  const int m = atoi(iso.substr(5, 2).c_str());
  const int d = atoi(iso.substr(8, 2).c_str());
  if (y < 2000 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) return "";
  static const int table[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  if (m < 3) y--;
  static const char* const names[] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
  return names[(y + y / 4 - y / 100 + y / 400 + table[m - 1] + d) % 7];
}

bool lunarParts(const std::string& iso, LunarParts& parts) {
  int year = 0, month = 0, day = 0;
  if (!parseIsoDate(iso, year, month, day)) return false;
  int32_t offset = -24;  // 2020-01-25 is lunar 2020-01-01
  for (int y = 2020; y < year; y++) offset += leapYear(y) ? 366 : 365;
  for (int m = 1; m < month; m++) offset += (m == 2 && leapYear(year)) ? 29 : kDaysInMonth[m - 1];
  offset += day - 1;
  if (offset < 0) return false;

  int lunarYear = 2020;
  uint32_t info = 0;
  int leapMonth = 0, monthCount = 0;
  while (lunarYear <= 2099) {
    info = kLunarYears[lunarYear - 2020];
    leapMonth = static_cast<int>((info >> 13) & 0x0f);
    monthCount = leapMonth ? 13 : 12;
    int yearDays = 0;
    for (int s = 1; s <= monthCount; s++) yearDays += (info & (1UL << (s - 1))) ? 30 : 29;
    if (offset < yearDays) break;
    offset -= yearDays;
    lunarYear++;
  }
  if (lunarYear > 2099) return false;
  int sequence = 1;
  for (; sequence <= monthCount; sequence++) {
    const int days = (info & (1UL << (sequence - 1))) ? 30 : 29;
    if (offset < days) break;
    offset -= days;
  }
  if (sequence > monthCount) return false;
  bool isLeap = false;
  int lunarMonth = sequence;
  if (leapMonth) {
    if (sequence == leapMonth + 1) {
      lunarMonth = leapMonth;
      isLeap = true;
    } else if (sequence > leapMonth + 1) {
      lunarMonth = sequence - 1;
    }
  }
  parts = {lunarYear, lunarMonth, static_cast<int>(offset + 1), isLeap};
  return true;
}

bool lunarDate(const std::string& iso, std::string& out) {
  LunarParts p;
  if (!lunarParts(iso, p)) return false;
  static const char* const stems[] = {"甲", "乙", "丙", "丁", "戊", "己", "庚", "辛", "壬", "癸"};
  static const char* const branches[] = {"子鼠", "丑牛", "寅虎", "卯兔", "辰龙", "巳蛇",
                                         "午马", "未羊", "申猴", "酉鸡", "戌狗", "亥猪"};
  out = stems[(p.year - 4) % 10];
  out += branches[(p.year - 4) % 12];
  out += "年";
  out += lunarMonthDay(p);
  return true;
}

std::string lunarMonthDay(const LunarParts& p) {
  static const char* const months[] = {"正", "二", "三", "四", "五", "六",
                                       "七", "八", "九", "十", "冬", "腊"};
  std::string out;
  if (p.month < 1 || p.month > 12 || p.day < 1 || p.day > 30) return out;
  if (p.leap) out += "闰";
  out += months[p.month - 1];
  out += "月";
  appendLunarDay(out, p.day);
  return out;
}

bool isShortMessage(const char* text) {
  if (!present(text)) return false;
  const size_t bytes = strlen(text);
  if (bytes > 72) return false;
  size_t count = 0;
  bool visible = false;
  for (size_t i = 0; i < bytes;) {
    const uint8_t first = static_cast<uint8_t>(text[i]);
    const size_t length = first < 0x80 ? 1
                          : (first >= 0xc2 && first <= 0xdf ? 2 : (first >= 0xe0 && first <= 0xef ? 3 : 0));
    if (!length || i + length > bytes || first < 0x20 || first == 0x7f) return false;
    for (size_t j = 1; j < length; ++j)
      if ((static_cast<uint8_t>(text[i + j]) & 0xc0) != 0x80) return false;
    if (length == 3 && ((first == 0xe0 && static_cast<uint8_t>(text[i + 1]) < 0xa0) ||
                        (first == 0xed && static_cast<uint8_t>(text[i + 1]) >= 0xa0)))
      return false;
    if (first != ' ') visible = true;
    if (++count > 24) return false;
    i += length;
  }
  return visible;
}

void prepareMessage(WeatherData& data) {
  if (isShortMessage(data.message.c_str())) return;
  // Reuse the daily forecast when air advice is missing or too long.
  data.message = "今日" + data.today.textDay + "，" + data.today.tempMin + "~" + data.today.tempMax + "℃";
  if (!isShortMessage(data.message.c_str()))
    data.message = "今日气温" + data.today.tempMin + "~" + data.today.tempMax + "℃";
}

}  // namespace weather
