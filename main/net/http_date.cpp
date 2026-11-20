#include "net/http_date.h"

#include <cstdio>
#include <cstring>

namespace {

int64_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

}  // namespace

bool parseHttpDate(const std::string& text, uint32_t& unixTime) {
  // IMF-fixdate: "Sun, 06 Nov 1994 08:49:37 GMT"
  static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char weekday[4] = {}, month[4] = {}, zone[4] = {};
  int day = 0, year = 0, hour = 0, minute = 0, second = 0;
  if (text.size() != 29 ||
      sscanf(text.c_str(), "%3s, %2d %3s %4d %2d:%2d:%2d %3s", weekday, &day, month, &year, &hour,
             &minute, &second, zone) != 8 ||
      strcmp(zone, "GMT") != 0)
    return false;
  int monthIndex = -1;
  for (int i = 0; i < 12; i++)
    if (strcmp(month, months[i]) == 0) monthIndex = i;
  if (monthIndex < 0 || year < 2021 || year > 2099 || day < 1 || day > 31 || hour > 23 ||
      minute > 59 || second > 60)
    return false;
  const int64_t days = daysFromCivil(year, static_cast<unsigned>(monthIndex + 1), static_cast<unsigned>(day));
  unixTime = static_cast<uint32_t>(days * 86400 + hour * 3600 + minute * 60 + second);
  return true;
}
