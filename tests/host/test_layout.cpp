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
