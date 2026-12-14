#include "ui/layout.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "ui/bitmaps.h"
#include "qrcodegen.h"
#include "weather/weather_parse.h"

namespace ui {
namespace {

using epd::Canvas;
using epd::Font;

// One-character string holding an icon glyph code. Code 0 yields "" and draws
// nothing, exactly as the original String(char(code)) did.
std::string iconText(int iconIndex) {
  if (iconIndex == kNoWeatherIcon) return std::string();
  const char code = static_cast<char>(weather::glyphForIcon(iconIndex));
  return code ? std::string(1, code) : std::string();
}

void text(Canvas& c, int x, int y, const std::string& s) {
  c.drawText(static_cast<int16_t>(x), static_cast<int16_t>(y), s.c_str());
}

// A forecast icon; nothing for weather that is not known.
void glyph(Canvas& c, int x, int y, int iconIndex) {
  if (iconIndex != kNoWeatherIcon) c.drawGlyph(static_cast<int16_t>(x), static_cast<int16_t>(y), weather::glyphForIcon(iconIndex));
}

std::string dayLine(const char* label, const DayForecast& day) {
  return std::string(label) + " " + day.tempMin + "°~" + day.tempMax + "°";
}

std::string conditions(const DayForecast& day) { return day.textDay + "/" + day.textNight; }

void notice(Canvas& c, int x1, const char* line1, int x2, const char* line2) {
  c.clear();
  c.setScale(2);
  c.setFont(Font::Text12);
  c.drawText(static_cast<int16_t>(x1), 0, line1);
  c.drawText(static_cast<int16_t>(x2), 0, line2);
}

}  // namespace

bool messageFits(const Canvas& c, bool withClock, const std::string& s) {
  return c.fitsText12(withClock ? 96 : 76, withClock ? 140 : 131, s.c_str(), 2);
}

void drawClockDigits(Canvas& c, const char d[4]) {
  c.setScale(1);
  c.drawBitmap(24, 132, 35, 72, bitmaps::kClockDigits[d[0] - '0']);
  c.drawBitmap(24, 169, 35, 72, bitmaps::kClockDigits[d[1] - '0']);
  c.drawBitmap(24, 206, 35, 72, bitmaps::kClockDigits[10]);
  c.drawBitmap(24, 220, 35, 72, bitmaps::kClockDigits[d[2] - '0']);
  c.drawBitmap(24, 255, 35, 72, bitmaps::kClockDigits[d[3] - '0']);
}

void clearClockArea(Canvas& c) {
  for (int row = kClockY0; row < epd::kHeight; ++row) memset(c.buffer() + row * 16 + 3, 0xff, 9);
}

void drawWeatherWithClock(Canvas& c, const WeatherData& w, const char digits[4]) {
  c.clear();
  c.setScale(1);
  c.setFont(Font::Icon50);
  text(c, 0, 0, iconText(w.nowIcon));

  c.setFont(Font::Text12);
  text(c, 68, 32, dayLine("今天", w.today));
  text(c, 80, 32, conditions(w.today));
  c.setFont(Font::Icon32);
  glyph(c, 65, 0, w.today.iconDay);
  c.drawXLine(0, 125, 63);

  c.setFont(Font::Text12);
  text(c, 98, 32, dayLine("明天", w.tomorrow));
  text(c, 110, 32, conditions(w.tomorrow));
  c.setFont(Font::Icon32);
  glyph(c, 95, 0, w.tomorrow.iconDay);
  c.drawXLine(0, 125, 95);

  c.setFont(Font::Text12);
  c.drawBitmap(48, 0, 12, 12, bitmaps::kCity);
  text(c, 48, 13, w.city);
  c.drawBitmap(48, 60, 12, 12, bitmaps::kAir);
  text(c, 48, 74, w.airQuality);
  text(c, 0, 130, w.dateLine);
  text(c, 12, 130, w.lunar);
  c.drawBitmap(96, 128, 12, 12, bitmaps::kMessage);
  text(c, 96, 140, w.message);

  drawClockDigits(c, digits);

  text(c, 5, 63, "RH:" + w.nowHumidity + "%");
  c.setFont(Font::Digits32);
  text(c, 16, 60, w.nowTemp + "°");
  c.drawYLine(5, 40, 58);
  c.invert(0, 127, 0, 127);
}

void drawWeatherOnly(Canvas& c, const WeatherData& w) {
  c.clear();
  c.setScale(1);
  c.setFont(Font::Icon80);
  glyph(c, 0, 16, w.nowIcon);
  c.setFont(Font::Icon32);
  glyph(c, 0, 113, w.today.iconDay);
  glyph(c, 28, 113, w.tomorrow.iconDay);
  c.drawXLine(114, 295, 30);
  c.drawXLine(114, 295, 57);

  c.setFont(Font::Text12);
  c.drawBitmap(80, 5, 12, 12, bitmaps::kCity);
  text(c, 80, 21, w.city);
  text(c, 112, 70, w.date.size() > 5 ? w.date.substr(5, 5) : "");
  text(c, 3, 145, dayLine("今天", w.today));
  text(c, 15, 145, conditions(w.today));
  text(c, 32, 145, dayLine("明天", w.tomorrow));
  text(c, 44, 145, conditions(w.tomorrow));
  c.drawBitmap(61, 116, 12, 12, bitmaps::kAir);
  text(c, 61, 131, "空气质量:" + w.airQuality);

  text(c, 96, 70, "RH:" + w.nowHumidity + "%");
  c.setFont(Font::Digits32);
  text(c, 96, 5, w.nowTemp + "°");
  c.drawYLine(96, 127, 67);
  c.setFont(Font::Text12);
  c.drawBitmap(76, 116, 12, 12, bitmaps::kMessage);
  text(c, 76, 131, w.message);
  c.invert(0, 128, 0, 113);
}

namespace {

// Canvas pixels: x along the 128 px edge (screen rows), y along the 296 px
// edge (screen columns). 0 = black.
void paint(Canvas& c, int x, int y, int xLen, int yLen, bool black) {
  for (int py = y; py < y + yLen; ++py)
    for (int px = x; px < x + xLen; ++px) {
      if (px < 0 || px >= epd::kWidth || py < 0 || py >= epd::kHeight) continue;
      uint8_t& byte = c.buffer()[py * 16 + px / 8];
      const uint8_t bit = static_cast<uint8_t>(0x80 >> (px % 8));
      byte = black ? static_cast<uint8_t>(byte & ~bit) : static_cast<uint8_t>(byte | bit);
    }
}

}  // namespace

void drawBatteryIcon(Canvas& c, uint8_t bars) {
  constexpr int kBodyW = 28, kTipW = 2, kTipH = 6;
  constexpr int top = kBatteryIconTop, left = kBatteryIconRight - kBatteryIconWidth + 1;
  paint(c, top, left, kBatteryIconHeight, kBatteryIconWidth, false);
  // 1 px outline with its four corner pixels left white (rounded look).
  paint(c, top, left, kBatteryIconHeight, kBodyW, true);
  paint(c, top + 1, left + 1, kBatteryIconHeight - 2, kBodyW - 2, false);
  for (int dx : {0, kBatteryIconHeight - 1})
    for (int dy : {0, kBodyW - 1}) paint(c, top + dx, left + dy, 1, 1, false);
  paint(c, top + (kBatteryIconHeight - kTipH) / 2, left + kBodyW, kTipH, kTipW, true);
  // Five 4x8 bars with 1 px gaps, filled from the left, 1 px inside the outline.
  if (bars > 5) bars = 5;
  for (int i = 0; i < bars; ++i) paint(c, top + 2, left + 2 + i * 5, 8, 4, true);
}

void drawWeatherFailed(Canvas& c) {
  notice(c, 16, "天气暂时获取失败", 50, "检查网络连接或按左侧EN键重试");
}

void drawWifiFailed(Canvas& c) { notice(c, 0, "WIFI连接失败", 32, "请重新配置或尝试重新启动"); }

bool drawPortal(Canvas& c, const std::string& ssid) {
  c.clear(); c.setScale(1); c.setFont(Font::Text12);
  c.drawText(8, 122, "扫码连接设备热点");
  c.drawText(32, 122, ssid.c_str());
  c.drawText(56, 122, "连接后打开设置页面");
  c.drawText(74, 122, "未弹出时浏览器访问");
  c.drawText(92, 122, "192.168.4.1");
  // Five minutes: portal::kJoinWindowMs. Once a phone joins, the full window applies.
  c.drawText(112, 122, "5分钟内连接热点，短按退出");
  uint8_t scratch[qrcodegen_BUFFER_LEN_FOR_VERSION(3)]{}, qr[qrcodegen_BUFFER_LEN_FOR_VERSION(3)]{};
  const std::string payload = "WIFI:T:nopass;S:" + ssid + ";;";
  if (!qrcodegen_encodeText(payload.c_str(), scratch, qr, qrcodegen_Ecc_MEDIUM, 1, 3, qrcodegen_Mask_AUTO, true)) return false;
  const int modules = qrcodegen_getSize(qr);
  // 3 px/module, four-module white margin on all sides, centered vertically.
  const int top = (128 - (modules + 8) * 3) / 2 + 12;
  for (int y = 0; y < modules; ++y) for (int x = 0; x < modules; ++x) {
    if (!qrcodegen_getModule(qr, x, y)) continue;
    for (int dy = 0; dy < 3; ++dy) for (int dx = 0; dx < 3; ++dx)
      c.setPixel(top + y * 3 + dy, 12 + x * 3 + dx);
  }
  return true;
}
void drawPortalEnded(Canvas& c) {
  c.clear(); c.setScale(1); c.setFont(Font::Text12);
  c.drawText(20, 20, "设置未完成");
  c.drawText(48, 20, "尚未保存设置");
  c.drawText(76, 20, "按键重新设置");
}

}  // namespace ui
