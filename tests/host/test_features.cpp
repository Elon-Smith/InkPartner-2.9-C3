// Phone-set pages (countdown, anniversary, personal card, daily quote):
// configuration round trip and compatibility, validation, and rendering with
// the real fonts - every built-in poem must fit and every character exist.
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <string>

#include "calendar/cn_calendar.h"
#include "cJSON.h"
#include "check.h"
#include "config/app_config.h"
#include "config/features.h"
#include "epd/canvas.h"
#include "kit/kit.h"
#include "ui/feature_pages.h"

namespace {

uint32_t china(int y, int m, int d, int hh = 9, int mm = 30) {
  return static_cast<uint32_t>(cal::daysFromCivil(y, m, d) * 86400LL + hh * 3600 + mm * 60 - 8 * 3600);
}

bool black(const epd::Canvas& c, int x, int y) { return !(c.buffer()[x * 16 + y / 8] & (0x80 >> (y % 8))); }

bool cornerWhite(const epd::Canvas& c) {
  for (int x = kit::kBattery.x; x < kit::kBattery.right(); ++x)
    for (int y = kit::kBattery.y; y < kit::kBattery.bottom(); ++y)
      if (black(c, x, y)) return false;
  return true;
}

int ink(const epd::Canvas& c) {
  int n = 0;
  for (int x = 0; x < 296; ++x)
    for (int y = 0; y < 128; ++y) n += black(c, x, y);
  return n;
}

// Renders and reports problems; also writes a PGM for a look.
bool clean(epd::Canvas& c, uint8_t page, const AppConfig& cfg, uint32_t now, const uint8_t* photo = nullptr,
           const char* pgm = nullptr) {
  if (!ui::drawFeaturePage(c, page, cfg, now, photo)) return false;
  const kit::Diag d = kit::diag();
  if (pgm) {
    std::ofstream out(check::path(std::string("build/host-tests/") + pgm), std::ios::binary);
    out << "P5\n296 128\n255\n";
    for (int y = 0; y < 128; ++y)
      for (int x = 0; x < 296; ++x) out.put(black(c, x, y) ? 0 : static_cast<char>(255));
  }
  if (d.overflow || d.missing || !cornerWhite(c) || ink(c) < 100) {
    printf("  page %u: overflow=%d missing=%d (%s) corner=%d ink=%d\n", page, d.overflow, d.missing, d.missingText,
           cornerWhite(c), ink(c));
    return false;
  }
  return true;
}

std::unique_ptr<cJSON, void (*)(cJSON*)> json(const char* text) { return {cJSON_Parse(text), cJSON_Delete}; }

}  // namespace

TEST(features_saved_config_keeps_older_firmware_working) {
  AppConfig c;
  c.wifiSsid = "home"; c.locationAuto = false; c.locationId = "101010100";
  c.pages = {uint8_t(Page::Countdown), uint8_t(Page::Weather), uint8_t(Page::Quote), uint8_t(Page::Calendar)};
  c.countdown.name = "考研"; c.countdown.date = {2026, 12, 19}; c.countdown.motto = "每天进步一点点";
  c.anniversary.title = "我们在一起"; c.anniversary.start = {2023, 5, 20}; c.anniversary.photo = true;
  c.card.name = "张小墨"; c.card.qr = "https://example.com";
  c.quote.enabled = true; c.quote.mine = true; c.quote.lines = {"今天也要好好吃饭", "慢慢来，比较快"};
  const std::string text = config::serialize(c);
  // Earlier firmware reads "pages" strictly: it only ever gets the four old names.
  CHECK(text.find("\"pages\":\"weather,calendar\"") != std::string::npos);
  CHECK(text.find("\"page_order\":\"countdown,weather,quote,calendar\"") != std::string::npos);
  AppConfig back;
  CHECK(config::parse(text.data(), text.size(), back));
  CHECK(back.pages == c.pages);
  CHECK(back.countdown.name == "考研" && back.countdown.date.day == 19 && back.countdown.motto == "每天进步一点点");
  CHECK(back.anniversary.photo && back.anniversary.start.year == 2023);
  CHECK(back.card.qr == "https://example.com" && back.quote.lines.size() == 2 && back.quote.mine);
  for (uint8_t p = 0; p < kPageCount; ++p) CHECK(config::pageReady(back, p));
  // A broken section is dropped alone; the rest (Wi-Fi!) still loads.
  std::string broken = text;
  const size_t at = broken.find("\"name\":\"考研\"");
  broken.replace(at, strlen("\"name\":\"考研\""), "\"name\":\"这个名字实在是太长了放不下\"");
  CHECK(config::parse(broken.data(), broken.size(), back));
  CHECK(back.countdown.name.empty() && !config::pageReady(back, uint8_t(Page::Countdown)));
  CHECK(back.wifiSsid == "home" && back.card.name == "张小墨");
  // Empty sections mean "not shown".
  AppConfig none;
  for (uint8_t p = uint8_t(Page::Countdown); p < kPageCount; ++p) CHECK(!config::pageReady(none, p));
}

TEST(features_validation_gives_clear_messages) {
  CountdownSettings cd;
  std::string error;
  CHECK(features::parseCountdown(json(R"({"name":"考研","date":"2026-12-19","motto":""})").get(), cd, error));
  CHECK(cd.ready() && cd.date.month == 12);
  CHECK(!features::parseCountdown(json(R"({"name":"一二三四五六七八九"})").get(), cd, error));
  CHECK(error.find("最多 8 个字") != std::string::npos);
  CHECK(!features::parseCountdown(json(R"({"date":"2026-02-30"})").get(), cd, error));
  CHECK(!features::parseCountdown(json(R"({"name":"a\nb"})").get(), cd, error));
  CHECK(!features::parseCountdown(json(R"({"extra":1})").get(), cd, error));
  CHECK(features::parseCountdown(json(R"({"lunar":true,"lunar_month":8,"lunar_day":15})").get(), cd, error));
  CHECK(cd.lunar && cd.yearly && cd.ready());
  CHECK(features::parseCountdown(json(R"({"name":"","date":""})").get(), cd, error));
  CHECK(!cd.ready());
  CardSettings card;
  CHECK(!features::parseCard(json(("{\"qr\":\"" + std::string(121, 'a') + "\"}").c_str()).get(), card, error));
  CHECK(error.find("二维码") != std::string::npos);
  QuoteSettings q;
  std::string many = "{\"lines\":[";
  for (int i = 0; i < 31; ++i) many += std::string(i ? "," : "") + "\"第" + std::to_string(i) + "句\"";
  CHECK(!features::parseQuote(json((many + "]}").c_str()).get(), q, error));
  CHECK(features::parseQuote(json(R"({"enabled":true,"mine":true,"lines":["  一句  ","",""]})").get(), q, error));
  CHECK(q.lines.size() == 1 && q.lines[0] == "一句" && q.ready());
  CHECK(features::characters("考研ab") == 4 && features::characters("\xff") == SIZE_MAX);
}

TEST(features_pages_render_cleanly_in_every_case) {
  epd::Canvas c(check::path("assets/fs").c_str());
  AppConfig cfg;
  const uint32_t day = china(2026, 12, 1);
  // Countdown: future, long name, today, past, yearly, lunar.
  cfg.countdown.name = "考研"; cfg.countdown.date = {2026, 12, 19}; cfg.countdown.motto = "每天进步一点点";
  CHECK(clean(c, uint8_t(Page::Countdown), cfg, day, nullptr, "feature-countdown.pgm"));
  cfg.countdown.name = "妈妈的六十大寿"; CHECK(clean(c, uint8_t(Page::Countdown), cfg, day));
  cfg.countdown.name = "一二三四五六七八"; CHECK(clean(c, uint8_t(Page::Countdown), cfg, day));
  CHECK(clean(c, uint8_t(Page::Countdown), cfg, china(2026, 12, 19)));
  CHECK(clean(c, uint8_t(Page::Countdown), cfg, china(2027, 3, 1)));
  cfg.countdown.date = {2099, 12, 31}; CHECK(clean(c, uint8_t(Page::Countdown), cfg, day));  // five digits
  cfg.countdown.date = {2000, 6, 1}; cfg.countdown.yearly = true; CHECK(clean(c, uint8_t(Page::Countdown), cfg, day));
  cfg.countdown.lunar = true; cfg.countdown.lunarMonth = 8; cfg.countdown.lunarDay = 15; cfg.countdown.motto = "";
  CHECK(clean(c, uint8_t(Page::Countdown), cfg, day, nullptr, "feature-countdown-lunar.pgm"));
  cfg.countdown.lunarMonth = 12; cfg.countdown.lunarDay = 30; CHECK(clean(c, uint8_t(Page::Countdown), cfg, day));
  // Anniversary: with and without a photo, day 1, 5 digits, before the start.
  uint8_t photo[features::kPhotoBytes];
  for (size_t i = 0; i < sizeof(photo); ++i) photo[i] = static_cast<uint8_t>((i / 16) % 2 ? 0xaa : 0x55);
  cfg.anniversary.title = "我们在一起"; cfg.anniversary.start = {2023, 5, 20}; cfg.anniversary.note = "2023.05.20 那天开始";
  CHECK(clean(c, uint8_t(Page::Anniversary), cfg, day, nullptr, "feature-anniversary.pgm"));
  cfg.anniversary.photo = true;
  CHECK(clean(c, uint8_t(Page::Anniversary), cfg, day, photo, "feature-anniversary-photo.pgm"));
  cfg.anniversary.note = "一二三四五六七八九十一二三四五六";  // 16 characters beside the photo: two lines
  CHECK(clean(c, uint8_t(Page::Anniversary), cfg, day, photo));
  cfg.anniversary.start = {1950, 1, 1}; CHECK(clean(c, uint8_t(Page::Anniversary), cfg, day, photo));
  cfg.anniversary.photo = false; CHECK(clean(c, uint8_t(Page::Anniversary), cfg, day));
  cfg.anniversary.start = {2026, 12, 1}; CHECK(clean(c, uint8_t(Page::Anniversary), cfg, day));
  cfg.anniversary.start = {2027, 1, 1}; CHECK(clean(c, uint8_t(Page::Anniversary), cfg, day));
  // Card: with and without QR, longest texts, longest QR.
  cfg.card.name = "张小墨"; cfg.card.role = "产品设计师"; cfg.card.line = "欢迎来聊 · 工位 A-12";
  CHECK(clean(c, uint8_t(Page::Card), cfg, day, nullptr, "feature-card.pgm"));
  cfg.card.qr = "https://example.com/inkpartner";
  CHECK(clean(c, uint8_t(Page::Card), cfg, day, nullptr, "feature-card-qr.pgm"));
  cfg.card.name = "欧阳一二三四"; cfg.card.role = "一二三四五六七八九十";
  cfg.card.line = "一二三四五六七八九十一二三四五六七八九十一二三四五六七八";
  cfg.card.qr = std::string("https://example.com/") + std::string(100, 'a');
  CHECK(clean(c, uint8_t(Page::Card), cfg, day));
  cfg.card.qr.clear(); CHECK(clean(c, uint8_t(Page::Card), cfg, day));
  // Quote: own lines of every length split into one or two rows.
  cfg.quote.enabled = true; cfg.quote.mine = true;
  cfg.quote.lines = {"今天也要好好吃饭", "慢慢来，比较快，日子都是一点一点过的", "一二三四五六七八九十一二三四五六七八九十一二"};
  for (int i = 0; i < 3; ++i) CHECK(clean(c, uint8_t(Page::Quote), cfg, day + i * 86400u));
  // Every built-in poem fits and every character is in the font.
  cfg.quote.mine = false;
  int bad = 0;
  std::set<unsigned> seen;
  for (unsigned i = 0; i < ui::kPoemCount; ++i) {
    const int number = cal::daysFromCivil(2026, 1, 1) + static_cast<int>(i);
    seen.insert(ui::poemIndex(number));
    if (!clean(c, uint8_t(Page::Quote), cfg, china(2026, 1, 1) + i * 86400u, nullptr, i == 0 ? "feature-quote.pgm" : nullptr)) {
      const auto& p = ui::kPoems[ui::poemIndex(number)];
      printf("  poem: %s / %s / %s\n", p.line1, p.line2, p.source);
      ++bad;
    }
  }
  CHECK(bad == 0);
  CHECK(seen.size() == ui::kPoemCount && ui::kPoemCount >= 366);  // a full year without repeats
  CHECK(ui::poemIndex(1000) != ui::poemIndex(1001));
  CHECK(!ui::drawFeaturePage(c, uint8_t(Page::Weather), cfg, day, nullptr));
}
