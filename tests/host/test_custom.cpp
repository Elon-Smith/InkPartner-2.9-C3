// Page kit (main/kit): text layout, fonts, QR, dates, refresh policy,
// rotation and the crash guard, plus the lenient saved page list.
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

#include "calendar/cn_calendar.h"
#include "check.h"
#include "config/app_config.h"
#include "epd/canvas.h"
#include "kit/kit.h"
#include "kit/runtime.h"

// The registry's weather footer hook; the tests make it throw to stand in for
// a page that crashes while drawing.
namespace {
bool footerThrows = false;
std::string footerText;
}
std::string ip29_weather_footer(const kit::Context&) {
  if (footerThrows) throw std::runtime_error("footer crashed");
  return footerText;
}

namespace {

uint32_t china(int y, int m, int d, int hh, int mm) {
  return static_cast<uint32_t>(cal::daysFromCivil(y, m, d) * 86400LL + hh * 3600 + mm * 60 - 8 * 3600);
}

bool black(const epd::Canvas& c, int x, int y) { return !(c.buffer()[x * 16 + y / 8] & (0x80 >> (y % 8))); }

int inkOutside(const epd::Canvas& c, kit::Rect r) {
  int n = 0;
  for (int x = 0; x < kit::kScreenW; ++x)
    for (int y = 0; y < kit::kScreenH; ++y)
      if (black(c, x, y) && !(x >= r.x && x < r.right() && y >= r.y && y < r.bottom())) ++n;
  return n;
}

int inkInside(const epd::Canvas& c, kit::Rect r) {
  int n = 0;
  for (int x = r.x; x < r.right(); ++x)
    for (int y = r.y; y < r.bottom(); ++y) n += black(c, x, y);
  return n;
}

}  // namespace

TEST(kit_page_kinds_send_only_the_two_stock_pages_to_stocks) {
  for (int id = 0; id < 256; ++id) {
    const auto kind = kit::kindOf(static_cast<uint8_t>(id));
    CHECK((kind == kit::PageKind::Stock) == (id == 2 || id == 3));
  }
  CHECK(kit::kindOf(0) == kit::PageKind::Weather);
  CHECK(kit::kindOf(1) == kit::PageKind::Local);
  for (int i = 0; i < kit::kMaxCustomPages; ++i) CHECK(kit::kindOf(uint8_t(kit::kCustomBase + i)) == kit::PageKind::Local);
}

TEST(kit_rotation_places_custom_pages_and_skips_faulted_ones) {
  using P = kit::Placement;
  const std::vector<uint8_t> setup{uint8_t(Page::Calendar), uint8_t(Page::Weather)};
  CHECK((kit::rotationFor(setup, 0, P::After, 0) == setup));
  CHECK((kit::rotationFor(setup, 2, P::After, 0) == std::vector<uint8_t>{1, 0, 0x40, 0x41}));
  CHECK((kit::rotationFor(setup, 2, P::Before, 0) == std::vector<uint8_t>{0x40, 0x41, 1, 0}));
  CHECK((kit::rotationFor(setup, 2, P::Only, 0) == std::vector<uint8_t>{0x40, 0x41}));
  CHECK((kit::rotationFor(setup, 2, P::Only, 1) == std::vector<uint8_t>{0x41}));
  CHECK((kit::rotationFor(setup, 2, P::Only, 3) == setup));  // all faulted: setup pages again
  CHECK((kit::rotationFor({}, 1, P::After, 0) == std::vector<uint8_t>{0, 0x40}));
  CHECK((kit::rotationFor({9, 0x40, 1, 1}, 0, P::After, 0) == std::vector<uint8_t>{1}));
  CHECK(kit::rotationFor(setup, 40, P::After, 0).size() == 2 + kit::kMaxCustomPages);
}

TEST(config_saved_pages_skip_unknown_names_instead_of_failing) {
  std::vector<uint8_t> pages;
  config::parseSavedPages("weather,foo,calendar", pages);
  CHECK((pages == std::vector<uint8_t>{0, 1}));
  config::parseSavedPages("foo", pages);
  CHECK((pages == std::vector<uint8_t>{0}));
  config::parseSavedPages("list,list,,chart", pages);
  CHECK((pages == std::vector<uint8_t>{3, 2}));
  // A whole saved file with a page name from a newer/older firmware still loads.
  AppConfig c;
  c.wifiSsid = "home"; c.locationAuto = false; c.locationId = "101010100";
  std::string json = config::serialize(c);
  const size_t at = json.find("\"page_order\":\"weather\"");
  CHECK(at != std::string::npos);
  json.replace(at, strlen("\"page_order\":\"weather\""), "\"page_order\":\"c.kaoyan,calendar\"");
  AppConfig back;
  CHECK(config::parse(json.data(), json.size(), back));
  CHECK((back.pages == std::vector<uint8_t>{1}));
  // The setup page input stays strict.
  CHECK(!config::parsePages("weather,foo", pages));
}

TEST(kit_refresh_policies_follow_the_local_clock) {
  const uint32_t t = china(2026, 12, 1, 10, 15);
  const uint32_t midnight = china(2026, 12, 2, 0, 0);
  CHECK(kit::nextRefresh(kit::Refresh::daily(), t) == midnight + 5);
  CHECK(kit::nextRefresh(kit::Refresh::everyMinutes(60), t) == china(2026, 12, 1, 11, 0) + 5);
  CHECK(kit::nextRefresh(kit::Refresh::everyMinutes(10), t) == china(2026, 12, 1, 10, 30) + 5);  // at least 30
  CHECK(kit::nextRefresh(kit::Refresh::everyMinutes(60), china(2026, 12, 1, 23, 50)) == midnight + 5);
  const auto hours = kit::Refresh::atHours(kit::hour(7) | kit::hour(12));
  CHECK(kit::nextRefresh(hours, china(2026, 12, 1, 8, 0)) == china(2026, 12, 1, 12, 0) + 5);
  CHECK(kit::nextRefresh(hours, china(2026, 12, 1, 13, 0)) == china(2026, 12, 2, 7, 0) + 5);
  CHECK(kit::nextRefresh(kit::Refresh::atHours(0), t) == midnight + 5);
  // Never sooner than a minute (a wake right on the boundary).
  CHECK(kit::nextRefresh(kit::Refresh::daily(), midnight - 2) >= midnight - 2 + 60);
}

TEST(kit_dates_count_days_like_people_do) {
  const auto ctx = kit::makeContext(china(2026, 12, 1, 9, 30));
  CHECK(ctx.date.year == 2026 && ctx.date.month == 12 && ctx.date.day == 1);
  CHECK(ctx.hour == 9 && ctx.minute == 30);
  CHECK(std::string(kit::weekdayName(ctx)) == "星期二");
  CHECK(kit::dateText(ctx) == "12月1日");
  CHECK(kit::daysUntil(ctx, 2026, 12, 1) == 0);
  CHECK(kit::daysUntil(ctx, 2026, 12, 19) == 18);
  CHECK(kit::daysUntil(ctx, 2026, 11, 30) == -1);
  CHECK(kit::daysSince(ctx, 2026, 11, 1) == 30);
  CHECK(kit::daysUntilAnnual(ctx, 12, 1) == 0);
  CHECK(kit::daysUntilAnnual(ctx, 11, 30) == 364);
  CHECK(kit::daysUntilAnnual(ctx, 2, 29) == cal::daysFromCivil(2027, 2, 28) - cal::daysFromCivil(2026, 12, 1));
  // Lunar: 2026-02-17 is the first day of the first lunar month.
  const auto newYear = kit::makeContext(china(2026, 2, 17, 8, 0));
  CHECK(kit::lunarText(newYear) == "正月初一");
  CHECK(kit::daysUntilLunarAnnual(newYear, 1, 1) == 0);
  const int toNext = kit::daysUntilLunarAnnual(ctx, 1, 1);
  CHECK(toNext > 0 && toNext < 120);
  const auto next = kit::makeContext(china(2026, 12, 1, 9, 30) + static_cast<uint32_t>(toNext) * 86400);
  CHECK(next.lunarMonth == 1 && next.lunarDay == 1 && !next.lunarLeap);
  CHECK(kit::daysUntilLunarAnnual(ctx, 13, 1) == -1);
  for (int i = 0; i < 400; ++i) {
    const int n = kit::dailyIndex(kit::makeContext(china(2026, 1, 1, 12, 0) + i * 86400), 7);
    CHECK(n >= 0 && n < 7);
  }
  CHECK(kit::dailyIndex(ctx, 7) != kit::dailyIndex(kit::makeContext(china(2026, 12, 2, 9, 30)), 7));
  CHECK(kit::str("%d天", 18) == "18天");
}

TEST(kit_text_wraps_inside_its_box_and_reports_what_did_not_fit) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  kit::Screen screen(canvas);
  screen.clear();
  const kit::Rect one{10, 10, 48, 12};
  auto fit = screen.text(one, "你好世界");
  CHECK(fit.fits && fit.lines == 1 && fit.width == 48 && fit.missing == 0);
  CHECK(inkInside(canvas, one) > 20 && inkOutside(canvas, one) == 0);

  screen.clear();
  const kit::Rect two{20, 30, 60, 26};
  fit = screen.text(two, "一二三四五六七八九十");
  CHECK(fit.fits && fit.lines == 2);
  CHECK(inkOutside(canvas, two) == 0);

  screen.clear();
  kit::resetDiag();
  const kit::Rect cut{20, 30, 60, 12};
  fit = screen.text(cut, "一二三四五六七八九十");
  CHECK(!fit.fits && fit.truncated && fit.lines == 1);
  CHECK(inkOutside(canvas, cut) == 0);
  CHECK(kit::diag().overflow == 1);

  // Latin words break at spaces.
  screen.clear();
  fit = screen.text({0, 0, 80, 40}, "hello world again");
  CHECK(fit.lines == 2 && fit.fits);

  // Emoji (4-byte UTF-8) and Chinese in an ASCII-only font are reported.
  screen.clear();
  kit::resetDiag();
  fit = screen.text({0, 0, 200, 12}, "OK😀");
  CHECK(!fit.fits && fit.missing == 1 && kit::diag().missing == 1);
  CHECK(std::string(kit::diag().missingText) == "😀");
  fit = screen.text({0, 20, 200, 70}, "12天", {kit::Font::Num60});
  CHECK(fit.missing == 1);

  // Big digits and centred lines.
  screen.clear();
  const kit::Rect big{0, 30, 296, 70};
  fit = screen.text(big, "128", {kit::Font::Num70, kit::Align::Center});
  CHECK(fit.fits && fit.width > 60 && fit.width < 200);
  CHECK(inkOutside(canvas, big) == 0 && inkInside(canvas, big) > 500);
  CHECK(screen.lineHeight({kit::Font::Num70}) == 70 && screen.lineHeight({kit::Font::Medium24}) == 24);
  CHECK(screen.textWidth("你好", {kit::Font::Medium24}) == 48);

  // White text on a black box.
  screen.clear();
  screen.fill({0, 0, 100, 20});
  screen.text({4, 4, 92, 12}, "倒计时", {kit::Font::Small12, kit::Align::Left, kit::VAlign::Top, 2, 0, true, true});
  CHECK(inkInside(canvas, {0, 0, 100, 20}) < 100 * 20);
}

TEST(kit_qr_and_shapes_stay_on_screen) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  kit::Screen screen(canvas);
  screen.clear();
  int size = 0;
  CHECK(screen.qr(180, 20, "https://example.com/inkpartner", 3, &size));
  CHECK(size > 60 && size < 100);
  CHECK(!screen.qr(250, 20, "https://example.com/inkpartner", 4));  // would leave the screen
  screen.frame({0, 0, 296, 128}, 2);
  CHECK(black(canvas, 0, 0) && black(canvas, 295, 127) && !black(canvas, 2, 2));
  screen.invert({0, 0, 1, 1});
  CHECK(!black(canvas, 0, 0));
  screen.line(-10, -10, 400, 300);  // clipped, no crash
}

TEST(kit_crash_guard_skips_a_hook_that_did_not_finish) {
  const uint32_t now = china(2026, 12, 1, 9, 0);
  CHECK(kit::checkGuard(true) == nullptr);  // power-on: clean
  footerText = "提醒";
  CHECK(kit::weatherFooter(now) == "提醒");
  footerThrows = true;
  bool threw = false;
  try { kit::weatherFooter(now); } catch (const std::exception&) { threw = true; }
  CHECK(threw);
  footerThrows = false;
  const char* faulted = kit::checkGuard(false);  // the next boot after the crash
  CHECK(faulted && std::string(faulted) == "weather_footer");
  CHECK(kit::weatherFooter(now).empty());  // skipped from now on
  CHECK(kit::checkGuard(false) == nullptr);
  CHECK(kit::checkGuard(true) == nullptr);  // power cycle clears it
  CHECK(kit::weatherFooter(now) == "提醒");
  footerText.clear();
  CHECK(kit::customCount() == 0 && std::strlen(kit::customHash()) == 8);
  CHECK((kit::rotation({0}) == std::vector<uint8_t>{0}));
  CHECK(kit::pageLabel(0) == "weather" && kit::pageLabel(3) == "list");
}

// The Skill's page templates (skill/inkpartner-29/templates) draw without cut
// text, missing characters or covering the battery corner on any day.
// Built only when that directory is present (tools/host_tests.ps1).
#ifdef IP29_SKILL_TEMPLATES
extern const kit::PageInfo ip29_page_countdown, ip29_page_photo_anniversary, ip29_page_nameplate_qr,
    ip29_page_daily_quote, ip29_page_blank;

TEST(kit_templates_render_cleanly_every_day) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  kit::Screen screen(canvas);
  const kit::PageInfo* pages[] = {&ip29_page_countdown, &ip29_page_photo_anniversary, &ip29_page_nameplate_qr,
                                  &ip29_page_daily_quote, &ip29_page_blank};
  for (const kit::PageInfo* page : pages) {
    int problems = 0;
    // Two years in daily steps: every quote, the countdown before/on/after its
    // day, anniversaries from day 1 to five digits.
    for (int day = 0; day < 730 && problems < 3; ++day) {
      const uint32_t t = china(2026, 1, 1, 9, 30) + static_cast<uint32_t>(day) * 86400u;
      screen.clear();
      kit::resetDiag();
      page->draw(screen, kit::makeContext(t));
      const kit::Diag& d = kit::diag();
      bool corner = true;
      for (int x = kit::kBattery.x; x < kit::kBattery.right(); ++x)
        for (int y = kit::kBattery.y; y < kit::kBattery.bottom(); ++y) corner = corner && !black(canvas, x, y);
      if (d.overflow || d.missing || !corner) {
        ++problems;
        printf("  %s day %d: overflow=%d missing=%d (%s) corner=%d\n", page->slug, day, d.overflow, d.missing,
               d.missingText, corner);
      }
    }
    CHECK(problems == 0);
    screen.clear();
    page->draw(screen, kit::makeContext(china(2026, 12, 1, 9, 30)));
    std::ofstream out(check::path(std::string("build/host-tests/template-") + page->slug + ".pgm"), std::ios::binary);
    out << "P5\n296 128\n255\n";
    for (int y = 0; y < 128; ++y)
      for (int x = 0; x < 296; ++x) out.put(black(canvas, x, y) ? 0 : static_cast<char>(255));
  }
  // An anniversary far in the past still fits (five digits).
  screen.clear();
  kit::resetDiag();
  ip29_page_photo_anniversary.draw(screen, kit::makeContext(china(2099, 12, 31, 9, 0)));
  CHECK(kit::diag().overflow == 0);
}
#endif
