#include "weather/snapshot.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "calendar/cn_calendar.h"
#include "weather/weather_parse.h"

namespace snapshot {
namespace {

// Copies at most size-1 bytes without cutting a UTF-8 character; false when cut.
template <size_t N>
bool put(char (&out)[N], const std::string& in) {
  size_t n = in.size() < N - 1 ? in.size() : N - 1;
  while (n > 0 && n < in.size() && (static_cast<unsigned char>(in[n]) & 0xc0) == 0x80) --n;
  memcpy(out, in.data(), n);
  out[n] = '\0';
  return n == in.size();
}

template <size_t N>
std::string get(const char (&in)[N]) { return std::string(in, strnlen(in, N)); }

void putDay(WeatherSnapshot::Day& out, const DayForecast& in) {
  put(out.tempMin, in.tempMin); put(out.tempMax, in.tempMax);
  put(out.textDay, in.textDay); put(out.textNight, in.textNight);
  out.iconDay = static_cast<int16_t>(in.iconDay); out.iconNight = static_cast<int16_t>(in.iconNight);
}

DayForecast getDay(const WeatherSnapshot::Day& in) {
  DayForecast d;
  d.tempMin = get(in.tempMin); d.tempMax = get(in.tempMax);
  d.textDay = get(in.textDay); d.textNight = get(in.textNight);
  d.iconDay = in.iconDay; d.iconNight = in.iconNight;
  return d;
}

constexpr const char* kUnknown = "--";

DayForecast unknownDay() {
  DayForecast d;
  d.tempMin = d.tempMax = d.textDay = d.textNight = kUnknown;
  d.iconDay = d.iconNight = kNoWeatherIcon;
  return d;
}

// Days since 1970-01-01 of "YYYY-MM-DD"; false when it is not one.
bool dayNumber(const std::string& iso, int32_t& days) {
  int y = 0, m = 0, d = 0;
  if (iso.size() != 10 || sscanf(iso.c_str(), "%4d-%2d-%2d", &y, &m, &d) != 3) return false;
  if (m < 1 || m > 12 || d < 1 || d > cal::daysInMonth(y, m)) return false;
  days = cal::daysFromCivil(y, m, d);
  return true;
}

}  // namespace

void store(WeatherSnapshot& out, const WeatherData& w, uint32_t fetchedAt, uint32_t hash) {
  WeatherSnapshot s{};
  // A text too long for its slot would show something else than the panel
  // did; such a snapshot is not kept (the page is downloaded again instead).
  bool ok = put(s.city, w.city) && put(s.date, w.date) && put(s.dateLine, w.dateLine) && put(s.lunar, w.lunar) &&
            put(s.message, w.message) && put(s.airQuality, w.airQuality) && put(s.aqi, w.aqi) &&
            put(s.nowTemp, w.nowTemp) && put(s.nowHumidity, w.nowHumidity) && put(s.nowText, w.nowText);
  putDay(s.today, w.today);
  putDay(s.tomorrow, w.tomorrow);
  s.nowIcon = static_cast<int16_t>(w.nowIcon);
  s.fetchedAt = fetchedAt;
  s.hash = hash;
  s.valid = ok ? 1 : 0;
  out = s;
}

bool load(const WeatherSnapshot& s, WeatherData& w) {
  if (s.valid != 1) return false;
  w = WeatherData{};
  w.city = get(s.city); w.date = get(s.date); w.dateLine = get(s.dateLine); w.lunar = get(s.lunar);
  w.message = get(s.message); w.airQuality = get(s.airQuality); w.aqi = get(s.aqi);
  w.nowTemp = get(s.nowTemp); w.nowHumidity = get(s.nowHumidity); w.nowText = get(s.nowText);
  w.nowIcon = s.nowIcon;
  w.today = getDay(s.today);
  w.tomorrow = getDay(s.tomorrow);
  return true;
}

bool fresh(const WeatherSnapshot& s, uint32_t now, uint32_t hash, uint16_t maxAgeMinutes, const std::string& isoToday) {
  if (s.valid != 1 || s.hash != hash || now < s.fetchedAt) return false;
  if (now - s.fetchedAt >= static_cast<uint32_t>(maxAgeMinutes) * 60U) return false;
  return isoToday == std::string(s.date, strnlen(s.date, sizeof(s.date)));
}

WeatherData offline(const WeatherSnapshot& s, uint32_t hash, const std::string& city, const std::string& isoToday,
                    bool recent) {
  WeatherData kept;
  int32_t today = 0, fetched = 0;
  const bool ours = s.hash == hash && load(s, kept) && dayNumber(isoToday, today) && dayNumber(kept.date, fetched);
  // A clock set back across midnight makes the download "tomorrow": it is
  // still the newest weather there is.
  const int32_t age = ours ? std::max<int32_t>(today - fetched, 0) : -1;
  WeatherData w;
  if (age == 0) {
    w = kept;
  } else {
    w.city = ours ? kept.city : city;
    if (age == 1 && recent) {
      w.nowTemp = kept.nowTemp; w.nowHumidity = kept.nowHumidity; w.nowText = kept.nowText;
      w.airQuality = kept.airQuality; w.aqi = kept.aqi; w.nowIcon = kept.nowIcon;
    } else {
      w.nowTemp = w.nowHumidity = w.nowText = w.airQuality = kUnknown;
      w.nowIcon = kNoWeatherIcon;
    }
    w.today = age == 1 ? kept.tomorrow : unknownDay();
    w.tomorrow = unknownDay();
  }
  w.date = isoToday;
  w.dateLine = isoToday + " " + weather::weekday(isoToday);
  if (!weather::lunarDate(isoToday, w.lunar)) w.lunar.clear();
  w.message.clear();
  return w;
}

}  // namespace snapshot
