#pragma once
// Screen layouts for the 128x296 panels (coordinates as in epd/canvas.h).
// Pure drawing on a Canvas; host-tested against the original firmware frames.
#include <cstdint>

#include "epd/canvas.h"
#include "weather/weather_data.h"

namespace ui {

// Clock area: rows 128..295 of bytes 3..11 (x 24..95).
constexpr int kClockX0 = 24, kClockX1 = 95, kClockY0 = 128, kClockY1 = 295;
bool messageFits(const epd::Canvas& canvas, bool withClock, const std::string& text);

// digits: "HHMM" as ASCII.
void drawClockDigits(epd::Canvas& canvas, const char digits[4]);
// Clears the clock area, keeping everything else (D panel minute update).
void clearClockArea(epd::Canvas& canvas);

// showTime=1: weather on the left, large clock on the right.
void drawWeatherWithClock(epd::Canvas& canvas, const WeatherData& weather, const char digits[4]);
// showTime=0: weather-only layout.
void drawWeatherOnly(epd::Canvas& canvas, const WeatherData& weather);

// Battery icon, drawn after either weather layout: 30x12, flush with the
// top-right corner (rows 0..11, columns 266..295; the case window shows the
// whole panel). It stays clear of the date line and, without the clock, of the
// "today" temperature and conditions lines. 0..5 bars.
constexpr int kBatteryIconWidth = 30, kBatteryIconHeight = 12;
constexpr int kBatteryIconTop = 0, kBatteryIconRight = epd::kHeight - 1;
void drawBatteryIcon(epd::Canvas& canvas, uint8_t bars);

void drawWeatherFailed(epd::Canvas& canvas);
void drawWifiFailed(epd::Canvas& canvas);
// Access point instructions; chipId as derived from the eFuse MAC.
bool drawPortal(epd::Canvas& canvas, const std::string& ssid);
void drawPortalEnded(epd::Canvas& canvas);

}  // namespace ui
