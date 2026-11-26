#pragma once
// Calendar facts for the month page: Mainland China local date (UTC+8, the
// same fixed offset as weather::localDate), the 24 solar terms and the next
// traditional / public festival. Pure functions, host tested.
#include <cstdint>
#include <string>

namespace cal {

struct Date {
  int year = 0, month = 0, day = 0;
  int weekday = 0;  // 0 = Sunday
};

Date localDate(uint32_t epoch);
// First second of the next local day.
uint32_t nextLocalMidnight(uint32_t epoch);
// Days since 1970-01-01 for a proleptic Gregorian date.
int32_t daysFromCivil(int year, int month, int day);
Date civilFromDays(int32_t days);
int daysInMonth(int year, int month);
std::string isoDate(const Date& date);  // "2026-11-26"

// Solar term index 0..23: 小寒, 大寒, 立春 ... 冬至 (term i falls in month i/2+1).
// Day of month for 2001..2099 (寿星 formula with the known corrections), 0 outside.
int solarTermDay(int year, int index);
const char* solarTermName(int index);
// Term that falls on this date, or nullptr.
const char* solarTermOn(const Date& date);

struct Festival {
  const char* name = nullptr;
  int days = -1;  // 0: today
};
// Nearest festival on or after `today` within about a year.
Festival nextFestival(const Date& today);
// Festival exactly on `date`, or nullptr.
const char* festivalOn(const Date& date);

}  // namespace cal
