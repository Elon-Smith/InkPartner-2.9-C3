// Screen layouts against frames rendered by the original Arduino firmware
// for Board1 (tests/golden/frames, model 0 = WX29, model 10 = 2.9D).
#include <cstring>
#include <fstream>

#include "check.h"
#include "epd/canvas.h"
#include "ui/layout.h"

namespace {

// The fixture used when the golden frames were recorded.
WeatherData fixture() {
  WeatherData w;
  w.city = "北京";
  w.airQuality = "优";
  w.aqi = "35";
  w.dateLine = "2026年10月2日";
  w.date = "10-02";
  w.lunar = "丙午年八月廿二";
  w.message = "天气晴朗，适宜出行";
  w.nowText = "晴";
  w.nowIcon = 100;
  w.nowTemp = "23";
  w.nowHumidity = "56";
  w.today = {"16", "27", "晴", "多云", 100, 0};
  w.tomorrow = {"15", "25", "小雨", "阴", 305, 0};
  return w;
}

bool matches(const epd::Canvas& canvas, int model, int state) {
  char name[64];
  snprintf(name, sizeof(name), "tests/golden/frames/model%d-state%d.bin", model, state);
  std::ifstream in(check::path(name), std::ios::binary);
  std::vector<uint8_t> golden((std::istreambuf_iterator<char>(in)), {});
  if (golden.size() != epd::kFrameBytes) {
    std::fprintf(stderr, "  missing %s\n", name);
    return false;
  }
  int bits = 0;
  for (size_t i = 0; i < epd::kFrameBytes; i++) bits += __builtin_popcount(golden[i] ^ canvas.buffer()[i]);
  if (bits) std::fprintf(stderr, "  %s: %d bits differ\n", name, bits);
  return bits == 0;
}

}  // namespace

TEST(layout_frames_match_original) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  const WeatherData w = fixture();
  for (int model : {0, 10}) {
    ui::drawWeatherOnly(canvas, w);
    CHECK(matches(canvas, model, 0));
    ui::drawWeatherWithClock(canvas, w, "1234");
    CHECK(matches(canvas, model, 1));
  }
}

TEST(layout_wx29_clock_window_matches_original) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  const char* times[] = {"0000", "0959", "1000", "1234", "1959", "2359", "0001"};
  for (int i = 0; i < 7; i++) {
    canvas.clear();
    ui::drawClockDigits(canvas, times[i]);
    CHECK(matches(canvas, 0, 9 + i));
  }
}

TEST(setup_qr_and_error_frames) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  CHECK(ui::drawPortal(canvas,"EPD29-ABCD"));
  // The join-time line starts at column 122 and must end on the panel.
  CHECK(canvas.measureText("5分钟内连接热点，短按退出") <= 296 - 122);
  auto write = [&](const char* name) {
    std::ofstream out(check::path(std::string("build/host-tests/")+name), std::ios::binary);
    out << "P5\n296 128\n255\n";
    for(int y=0;y<128;++y) for(int x=0;x<296;++x) {
      const unsigned char pixel = canvas.buffer()[x*16+y/8] & (0x80>>(y%8)) ? 255 : 0;
      out.write(reinterpret_cast<const char*>(&pixel),1);
    }
  };
  write("setup.pgm");
  ui::drawWeatherFailed(canvas); write("weather-error.pgm");
  ui::drawPortalEnded(canvas); write("setup-ended.pgm");
}

TEST(news_text_stays_inside_two_line_message_box) {
  epd::Canvas with(check::path("assets/fs").c_str()), without(check::path("assets/fs").c_str());
  const char* samples[] = {"中新：国内新航线开通", "中新：2026年科技大会召开", "中新：一二三四五六七八九十一二三四五六七八九十一"};
  for (bool clock : {true, false}) for (const auto* sample : samples) {
    auto w = fixture(); w.message = sample;
    CHECK(ui::messageFits(with, clock, w.message));
    if (clock) ui::drawWeatherWithClock(with, w, "1234"); else ui::drawWeatherOnly(with, w);
    w.message.clear();
    if (clock) ui::drawWeatherWithClock(without, w, "1234"); else ui::drawWeatherOnly(without, w);
    int changed = 0;
    for (int y = 0; y < 296; ++y) for (int x = 0; x < 128; ++x) {
      if ((with.buffer()[y*16+x/8] ^ without.buffer()[y*16+x/8]) & (0x80>>(x%8))) {
        ++changed; CHECK(x >= (clock ? 96 : 76) && x < (clock ? 121 : 101) && y >= (clock ? 140 : 131));
      }
    }
    CHECK(changed > 0);
    if (clock) {
      const std::vector<uint8_t> before(with.buffer(), with.buffer() + epd::kFrameBytes);
      ui::clearClockArea(with); ui::drawClockDigits(with, "1235");
      for(int y=140;y<296;++y)for(int x=96;x<128;++x)
        CHECK((with.buffer()[y*16+x/8] & (0x80>>(x%8))) == (before[y*16+x/8] & (0x80>>(x%8))));
    }
  }
}

namespace {
bool white(const epd::Canvas& c, int x, int y) { return c.buffer()[y * 16 + x / 8] & (0x80 >> (x % 8)); }
void writePgm(const epd::Canvas& c, const char* name) {
  std::ofstream out(check::path(std::string("build/host-tests/") + name), std::ios::binary);
  out << "P5\n296 128\n255\n";
  for (int x = 0; x < 128; ++x) for (int y = 0; y < 296; ++y) {
    const unsigned char pixel = white(c, x, y) ? 255 : 0;
    out.write(reinterpret_cast<const char*>(&pixel), 1);
  }
}
}  // namespace

// The icon sits flush with the top-right corner, in blank space next to the
// longest date and temperature lines, and changes nothing outside its box.
TEST(battery_icon_stays_in_free_top_right_corner) {
  epd::Canvas c(check::path("assets/fs").c_str());
  WeatherData w = fixture();
  w.dateLine = "2026-12-31 周四";
  w.lunar = "丙午年十一月廿二";
  w.today = {"-30", "-25", "大暴雨到特大暴雨", "大暴雨到特大暴雨", 0, 0};
  const int left = ui::kBatteryIconRight - ui::kBatteryIconWidth + 1, top = ui::kBatteryIconTop;
  for (bool clock : {true, false}) {
    if (clock) ui::drawWeatherWithClock(c, w, "2359"); else ui::drawWeatherOnly(c, w);
    for (int x = top; x < top + ui::kBatteryIconHeight; ++x)
      for (int y = left - 2; y < epd::kHeight; ++y) CHECK(white(c, x, y));
    const std::vector<uint8_t> before(c.buffer(), c.buffer() + epd::kFrameBytes);
    ui::drawBatteryIcon(c, 5);
    int changed = 0;
    for (int y = 0; y < epd::kHeight; ++y) for (int x = 0; x < epd::kWidth; ++x) {
      if (!((before[y * 16 + x / 8] ^ c.buffer()[y * 16 + x / 8]) & (0x80 >> (x % 8)))) continue;
      ++changed;
      CHECK(x >= top && x < top + ui::kBatteryIconHeight && y >= left && y <= ui::kBatteryIconRight);
    }
    CHECK(changed > 0);
  }
}

// Exact shape: 28x12 outline with open corners, 2x6 tip, five 4x8 bars.
TEST(battery_icon_bar_shapes) {
  epd::Canvas c(check::path("assets/fs").c_str());
  const int left = ui::kBatteryIconRight - ui::kBatteryIconWidth + 1, top = ui::kBatteryIconTop;
  CHECK(top == 0 && ui::kBatteryIconRight == epd::kHeight - 1);  // flush with the corner
  auto blackIn = [&](int x0, int y0, int xs, int ys) {
    int n = 0;
    for (int x = x0; x < x0 + xs; ++x) for (int y = y0; y < y0 + ys; ++y) n += !white(c, x, y);
    return n;
  };
  const int outline = 2 * 28 + 2 * 10 - 4;  // perimeter of 28x12 minus four corners
  for (int bars = 0; bars <= 5; ++bars) {
    c.clear();
    ui::drawBatteryIcon(c, static_cast<uint8_t>(bars));
    CHECK(blackIn(top, left, 12, 28) == outline + bars * 32);
    CHECK(blackIn(top + 3, left + 28, 6, 2) == 12);
    CHECK(blackIn(top + 2, left + 2, 8, 24) == bars * 32);
    CHECK(blackIn(0, 0, epd::kWidth, epd::kHeight) == outline + 12 + bars * 32);
    CHECK(white(c, top, left) && white(c, top + 11, left + 27));
  }
  c.clear();
  ui::drawBatteryIcon(c, 9);  // clamped to five
  CHECK(blackIn(top + 2, left + 2, 8, 24) == 5 * 32);

  // Visual acceptance frames (build/host-tests/battery-*.pgm).
  WeatherData w = fixture();
  ui::drawWeatherWithClock(c, w, "1234"); ui::drawBatteryIcon(c, 3);
  writePgm(c, "battery-clock.pgm");
  ui::drawWeatherOnly(c, w); ui::drawBatteryIcon(c, 3);
  writePgm(c, "battery-weather.pgm");
}
