// Exercise the production RSS parser/font selection with a downloaded feed,
// then render both layouts. No hardware or network access in this executable.
#include "news/rss.h"
#include "ui/layout.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>

bool fits(void* context, const std::string& text) {
  return ui::messageFits(*static_cast<epd::Canvas*>(context), true, text);
}
bool writeImage(const epd::Canvas& canvas, const std::string& path) {
  std::ofstream out(path, std::ios::binary);
  out << "P5\n296 128\n255\n";
  for (int y = 0; y < 128; ++y) for (int x = 0; x < 296; ++x) {
    const unsigned char pixel = canvas.buffer()[x * 16 + y / 8] & (0x80 >> (y % 8)) ? 255 : 0;
    out.write(reinterpret_cast<const char*>(&pixel), 1);
  }
  return out.good();
}
int main(int argc, char** argv) {
  if (argc != 5) { std::cerr << "usage: news_probe <font-directory> <rss-file> <unix-time> <output-prefix>\n"; return 2; }
  std::ifstream in(argv[2], std::ios::binary);
  if (!in) return 2;
  epd::Canvas canvas(argv[1]); news::Rss parser(static_cast<uint32_t>(strtoul(argv[3], nullptr, 10)), {fits, &canvas});
  HttpBodyAction result = HttpBodyAction::Continue;
  size_t read = 0;
  while (in && result == HttpBodyAction::Continue) {
    char chunk[128]; in.read(chunk, sizeof(chunk)); const auto n = in.gcount();
    read += n; result = parser.consume(chunk, n);
  }
  if (result != HttpBodyAction::Complete) { std::cerr << "no usable headline\n"; return 1; }
  std::cout << "bytes consumed <= " << read << "\npublishedAt=" << parser.publishedAt() << "\n" << news::kPrefix << parser.title() << "\n";
  // Weather is a layout fixture, not a device/weather service reading.
  WeatherData w; w.city="北京"; w.airQuality="优"; w.dateLine="2026-11-15 周日"; w.lunar="丙午马年十月初七";
  w.date="2026-11-15"; w.nowIcon=100; w.nowTemp="18"; w.nowHumidity="56";
  w.today={"10","18","晴","多云",100,101}; w.tomorrow={"9","17","多云","晴",101,100};
  w.message=std::string(news::kPrefix)+parser.title();
  ui::drawWeatherWithClock(canvas,w,"2058");
  if(!writeImage(canvas,std::string(argv[4])+"-clock.pgm")) return 2;
  ui::drawWeatherOnly(canvas,w);
  return writeImage(canvas,std::string(argv[4])+"-weather.pgm") ? 0 : 2;
}
