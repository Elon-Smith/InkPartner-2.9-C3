// Host preview of the custom pages (main/custom/**) and the weather footer,
// drawn by the real page kit, fonts and layouts at 296 x 128.
//   preview --root <workspace> --out <dir> [--page <slug>|footer|all]
//           [--time 2026-12-24T08:00] [--screen epd2in9d] [--bars 4]
// Writes <out>/<slug>.pgm per page and prints a JSON report on stdout.
// Built and run by the Skill's scripts/preview.py (one process per page).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

#include "calendar/cn_calendar.h"
#include "epd/canvas.h"
#include "kit/kit.h"
#include "kit/runtime.h"
#include "ui/layout.h"
#include "weather/weather_data.h"

namespace {

std::string arg(int argc, char** argv, const char* name, const char* fallback) {
  for (int i = 1; i + 1 < argc; ++i)
    if (!strcmp(argv[i], name)) return argv[i + 1];
  return fallback;
}

bool parseTime(const std::string& s, uint32_t& out) {
  int y = 0, mo = 0, d = 0, h = 0, mi = 0;
  if (sscanf(s.c_str(), "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) != 5) return false;
  out = static_cast<uint32_t>(cal::daysFromCivil(y, mo, d) * 86400LL + h * 3600 + mi * 60 - 8 * 3600);
  return true;
}

std::string iso(uint32_t t) {
  const uint32_t local = t + 8 * 3600;
  const cal::Date d = cal::civilFromDays(static_cast<int32_t>(local / 86400));
  char buf[32];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02u:%02u", d.year, d.month, d.day, local % 86400 / 3600,
           local % 3600 / 60);
  return buf;
}

bool writePgm(const epd::Canvas& canvas, const std::string& path) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return false;
  fprintf(f, "P5\n296 128\n255\n");
  for (int y = 0; y < 128; ++y)
    for (int x = 0; x < 296; ++x) {
      const unsigned char pixel = canvas.buffer()[x * 16 + y / 8] & (0x80 >> (y % 8)) ? 255 : 0;
      fputc(pixel, f);
    }
  return fclose(f) == 0;
}

std::string json(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
    else out += c;
  }
  return out + "\"";
}

void report(bool first, const char* slug, const char* title, const std::string& file, double ms,
            const std::string& next, const char* extra) {
  const kit::Diag& d = kit::diag();
  printf("%s{\"slug\":%s,\"title\":%s,\"file\":%s,\"overflow\":%d,\"missing\":%d,\"missingText\":%s,"
         "\"batteryTouched\":%s,\"ms\":%.1f,\"nextRefresh\":%s%s}",
         first ? "" : ",", json(slug).c_str(), json(title).c_str(), json(file).c_str(), d.overflow, d.missing,
         json(d.missingText).c_str(), d.batteryTouched ? "true" : "false", ms, json(next).c_str(), extra);
}

WeatherData sampleWeather() {
  WeatherData w;
  w.city = "北京";
  w.date = "2026-12-24";
  w.dateLine = "2026-12-24 周四";
  w.lunar = "丙午年冬月十六";
  w.airQuality = "良";
  w.aqi = "62";
  w.nowIcon = 1;
  w.nowTemp = "3";
  w.nowHumidity = "35";
  w.nowText = "晴";
  w.today = {"-4", "5", "晴", "晴", 1, 1};
  w.tomorrow = {"-3", "6", "多云", "晴", 2, 1};
  return w;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string root = arg(argc, argv, "--root", ".");
  const std::string out = arg(argc, argv, "--out", "build/preview");
  const std::string only = arg(argc, argv, "--page", "all");
  const std::string screen = arg(argc, argv, "--screen", "epd2in9d");
  const int bars = atoi(arg(argc, argv, "--bars", "4").c_str());
  uint32_t now = 0;
  if (!parseTime(arg(argc, argv, "--time", "2026-12-24T08:00"), now)) {
    fprintf(stderr, "bad --time, expected YYYY-MM-DDTHH:MM\n");
    return 2;
  }
  // The canvas keeps a short font directory (64 bytes, "/fs" on the device):
  // work from the workspace root and use the relative path.
  if (chdir(root.c_str()) != 0) {
    fprintf(stderr, "cannot open workspace %s\n", root.c_str());
    return 2;
  }
  epd::Canvas canvas("assets/fs");
  printf("{\"time\":%s,\"custom\":%s,\"pages\":[", json(iso(now)).c_str(), json(kit::customHash()).c_str());
  bool first = true, found = false;
  for (size_t i = 0; i < kit::customCount(); ++i) {
    const uint8_t id = static_cast<uint8_t>(kit::kCustomBase + i);
    const char* slug = kit::customSlug(id);
    if (only != "all" && only != slug) continue;
    found = true;
    const auto start = std::chrono::steady_clock::now();
    kit::render(id, canvas, now, screen.c_str());
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const kit::Diag diag = kit::diag();
    ui::drawBatteryIcon(canvas, static_cast<uint8_t>(bars));
    const std::string file = out + "/" + slug + ".pgm";
    writePgm(canvas, file);
    report(first, slug, kit::customTitle(id), file, ms, iso(kit::pageNextRefresh(id, now)), "");
    first = false;
    (void)diag;
  }
  if (only == "all" || only == "footer") {
    const std::string text = kit::weatherFooter(now);
    if (!text.empty() || only == "footer") {
      found = true;
      WeatherData w = sampleWeather();
      const bool fitsClock = ui::messageFits(canvas, true, text);
      const bool fitsPlain = ui::messageFits(canvas, false, text);
      w.message = text.empty() ? "（未设置底部提醒，显示新闻标题）" : text;
      canvas.clear();
      ui::drawWeatherWithClock(canvas, w, "0800");
      ui::drawBatteryIcon(canvas, static_cast<uint8_t>(bars));
      const std::string file = out + "/footer.pgm";
      writePgm(canvas, file);
      canvas.clear();
      ui::drawWeatherOnly(canvas, w);
      ui::drawBatteryIcon(canvas, static_cast<uint8_t>(bars));
      writePgm(canvas, out + "/footer-noclock.pgm");
      std::string extra = std::string(",\"text\":") + json(text) + ",\"fitsWithClock\":" + (fitsClock ? "true" : "false") +
                          ",\"fitsWithoutClock\":" + (fitsPlain ? "true" : "false");
      kit::resetDiag();
      report(first, "footer", "天气页底部提醒", file, 0, "", extra.c_str());
      first = false;
    }
  }
  printf("]}\n");
  if (!found && only != "all") {
    fprintf(stderr, "page not found: %s\n", only.c_str());
    return 3;
  }
  return 0;
}
