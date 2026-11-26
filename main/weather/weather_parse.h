#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "weather/weather_data.h"

namespace weather {
enum class Failure : uint8_t { None = 0, Transient, RateLimited, Configuration, Permanent };
struct Location { std::string id, name; };
bool validAreaId(const std::string& id);
bool parseLocation(const std::string& body, Location& out);
bool parseSearch(const std::string& body, std::vector<Location>& out);
// currentDate is trusted local YYYY-MM-DD. Align by date, never by array position.
bool parseWeather(const std::string& body, const std::string& currentDate, WeatherData& out);
std::string localDate(uint32_t epoch);  // Mainland China (UTC+8)
int mapIcon(int iconCode);
uint8_t glyphForIcon(int iconIndex);
std::string weekday(const std::string& isoDate);
bool lunarDate(const std::string& isoDate, std::string& out);
struct LunarParts { int year = 0, month = 0, day = 0; bool leap = false; };
// Numeric lunar date for 2020-01-25..2099; month 1..12, day 1..30.
bool lunarParts(const std::string& isoDate, LunarParts& out);
std::string lunarMonthDay(const LunarParts& parts);  // "闰四月初一"
bool isShortMessage(const char* text);
void prepareMessage(WeatherData& data);
}  // namespace weather
