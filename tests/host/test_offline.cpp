#include "check.h"
#include "calendar/cn_calendar.h"
#include "net/clock_drift.h"
#include "net/offline_policy.h"
#include "ui/layout.h"
#include "ui/power_screens.h"
#include "weather/snapshot.h"
#include "weather/weather_parse.h"
#include <algorithm>
#include <cstring>

using wifi::ConnectStatus;

TEST(offline_only_completed_absent_scan_counts) {
  CHECK(wifi::scanOutcome(false, 0) == ConnectStatus::Timeout);
  CHECK(wifi::scanOutcome(true, 0) == ConnectStatus::NetworkNotFound);
  CHECK(wifi::scanOutcome(true, 1) == ConnectStatus::Connected);
  for (auto status : {ConnectStatus::Connected, ConnectStatus::AuthFailed, ConnectStatus::IpTimeout,
                      ConnectStatus::Timeout, ConnectStatus::DriverError}) {
    offline::State s;
    offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, 100);
    offline::recordAutomatic(s, status, 400);
    CHECK(s.mode == offline::Mode::Normal);
    offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, 500);
    CHECK(s.mode == offline::Mode::RetryPending);
  }
}

TEST(offline_five_minutes_then_hourly_never_final) {
  offline::State s;
  // An unsynchronized epoch is sufficient: no NTP required to retry.
  offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, 5);
  CHECK(s.mode == offline::Mode::RetryPending && s.retryAt == 305);
  for (uint32_t now = 5; now < 305; ++now) {
    CHECK(!offline::retryDue(s, now));
    CHECK(offline::nextSleep(s, now, true, 60) == std::min(305U - now, 60U));
    CHECK(offline::nextSleep(s, now, false, 60) == 305U - now);
  }
  CHECK(offline::retryDue(s, 305));
  // Still missing: an hour, and again an hour, for as long as it takes.
  uint32_t now = 305;
  for (int i = 0; i < 48; ++i) {
    offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, now);
    CHECK(s.mode == offline::Mode::Away && s.retryAt == now + 3600);
    CHECK(!offline::retryDue(s, now + 3599) && offline::retryDue(s, now + 3600));
    CHECK(offline::nextSleep(s, now, true, 42) == 42 && offline::nextSleep(s, now, false, 42) == 3600);
    now += 3600;
  }
  offline::recordAutomatic(s, ConnectStatus::Cancelled, now);
  CHECK(s.mode == offline::Mode::Away);
  offline::recordAutomatic(s, ConnectStatus::Connected, now);
  CHECK(s.mode == offline::Mode::Normal && !offline::retryDue(s, now));
}

TEST(offline_retry_deadline_wrap_and_clock_jumps) {
  offline::State s;
  offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, UINT32_MAX - 100);
  CHECK(offline::remaining(s, UINT32_MAX - 100) == 300);
  CHECK(offline::remaining(s, 198) == 1);
  CHECK(offline::retryDue(s, 199));
  CHECK(offline::nextSleep(s, 198, true, 61) == 1);
  CHECK(offline::nextSleep(s, 198, false, 61) == 1);
  // The hourly retry may be moved to the weather hours (up to a day); a clock
  // jump never postpones it further.
  s = {offline::Mode::Away, 1000 + 20 * 3600};
  CHECK(offline::remaining(s, 1000) == 20 * 3600);
  s = {offline::Mode::Away, 1000 + 30 * 3600};
  CHECK(offline::remaining(s, 1000) == offline::kAwayMaxSeconds);
  s = {offline::Mode::RetryPending, 1000 + 3600};
  CHECK(offline::remaining(s, 1000) == offline::kRetrySeconds);
}

TEST(clock_drift_learns_the_rate_from_ntp_steps) {
  ClockDrift d;
  const int64_t us = 1700000000LL * 1000000;
  // A first sync only anchors; a short interval only re-anchors.
  CHECK(!drift::learn(d, 5000000, 1700000000, us));
  CHECK(d.anchorUnix == 1700000000 && d.ppm == 0);
  CHECK(!drift::learn(d, 2000000, 1700000000 + 3600, us));
  CHECK(d.anchorUnix == 1700000000 + 3600 && d.ppm == 0 && d.samples == 0);
  // 6 h later the clock was 25.92 s fast: 1200 ppm.
  uint32_t t = 1700000000 + 3600 + 6 * 3600;
  CHECK(drift::learn(d, 25920000, t, us));
  CHECK(d.ppm == 1200 && d.samples == 1 && d.anchorUnix == t);
  // Corrected since at 1200 ppm, still 2.16 s fast after 6 h: measured 1300, averaged.
  t += 6 * 3600;
  CHECK(drift::learn(d, 2160000, t, us));
  CHECK(d.ppm == 1250 && d.samples == 2);
  // Slow by as much (over-corrected): measured 1150, averaged to 1200.
  t += 6 * 3600;
  CHECK(drift::learn(d, -2160000, t, us));
  CHECK(d.ppm == 1200);
  // Not the RC clock: rejected, but the anchor moves on.
  t += 6 * 3600;
  CHECK(!drift::learn(d, 6 * 3600LL * 5000, t, us));
  CHECK(d.ppm == 1200 && d.anchorUnix == t);
  // Set from another source: rate kept, no anchor for the next step.
  drift::forget(d, us);
  CHECK(d.ppm == 1200 && d.anchorUnix == 0);
  CHECK(!drift::learn(d, 99000000, t + 86400, us));
  CHECK(d.ppm == 1200 && d.anchorUnix == t + 86400);
  // A long offline stretch is the best measurement: 3 days, 25.92 s fast.
  CHECK(drift::learn(d, 25920000, t + 4 * 86400, us));
  CHECK(d.ppm == (1200 + 1300) / 2);
}

TEST(clock_drift_correction_follows_elapsed_time) {
  ClockDrift d;
  int64_t now = 1700000000LL * 1000000;
  CHECK(drift::correctionUs(d, now) == 0);  // nothing learned yet
  d.ppm = 1300;
  drift::anchor(d, 1700000000, now);
  int64_t total = 0;
  // One minute wake after another for a day: 112.32 s taken off in all.
  for (int i = 0; i < 1440; ++i) {
    now += 60000000;
    const int64_t c = drift::correctionUs(d, now);
    CHECK(c >= 77999 && c <= 78000);
    now -= c;  // the caller shifts the clock back
    total += c;
  }
  CHECK(total >= 112319000 && total <= 112320000);
  // A clock that went backwards is never corrected.
  CHECK(drift::correctionUs(d, now - 1000000) == 0);
  d.ppm = -500;
  CHECK(drift::correctionUs(d, now + 2000000) == -1500);  // 3 s since the last call
}

namespace {
WeatherData downloaded(const std::string& date) {
  WeatherData w;
  w.city = "北京"; w.date = date; w.dateLine = date + " 周五"; w.lunar = "丙午年冬月初三";
  w.message = "中新：要闻"; w.airQuality = "良"; w.aqi = "60";
  w.nowTemp = "-3"; w.nowHumidity = "35"; w.nowText = "晴"; w.nowIcon = 0;
  w.today = {"-8", "2", "晴", "晴", 0, 0};
  w.tomorrow = {"-6", "4", "多云", "阴", 1, 2};
  return w;
}
}  // namespace

TEST(snapshot_offline_view_moves_on_by_day) {
  WeatherSnapshot s{};
  snapshot::store(s, downloaded("2026-12-11"), 1765440000, 7);
  // Same day: the weather as downloaded, the headline left out.
  WeatherData w = snapshot::offline(s, 7, "其他", "2026-12-11");
  CHECK(w.city == "北京" && w.nowTemp == "-3" && w.today.tempMax == "2" && w.tomorrow.textDay == "多云");
  CHECK(w.message.empty() && w.date == "2026-12-11" && w.dateLine == "2026-12-11 周五");
  // The next day: yesterday's tomorrow is today, the rest is not known.
  w = snapshot::offline(s, 7, "其他", "2026-12-12");
  CHECK(w.city == "北京" && w.date == "2026-12-12" && w.dateLine == "2026-12-12 周六");
  CHECK(w.today.tempMin == "-6" && w.today.textNight == "阴" && w.today.iconDay == 1);
  CHECK(w.tomorrow.tempMin == "--" && w.tomorrow.textDay == "--" && w.tomorrow.iconDay == kNoWeatherIcon);
  CHECK(w.nowTemp == "--" && w.nowHumidity == "--" && w.airQuality == "--" && w.nowIcon == kNoWeatherIcon);
  std::string lunar;
  CHECK(weather::lunarDate("2026-12-12", lunar) && w.lunar == lunar && !lunar.empty());
  CHECK(w.message.empty());
  // Downloaded within the update interval (just before midnight): the current
  // conditions are still those of the download.
  w = snapshot::offline(s, 7, "其他", "2026-12-12", true);
  CHECK(w.nowTemp == "-3" && w.airQuality == "良" && w.nowIcon == 0 && w.today.tempMin == "-6" && w.tomorrow.tempMin == "--");
  // Two days and more, a clock gone back, another area or none: all "--".
  for (const char* today : {"2026-12-13", "2027-03-01"}) {
    w = snapshot::offline(s, 7, "其他", today);
    CHECK(w.city == "北京" && w.today.tempMin == "--" && w.today.iconDay == kNoWeatherIcon && w.nowTemp == "--");
    CHECK(w.date == today);
  }
  // A clock set back across midnight: the download is still the newest weather.
  w = snapshot::offline(s, 7, "其他", "2026-12-10");
  CHECK(w.nowTemp == "-3" && w.today.tempMax == "2" && w.date == "2026-12-10" && w.message.empty());
  w = snapshot::offline(s, 8, "上海", "2026-12-11");
  CHECK(w.city == "上海" && w.today.textDay == "--");
  w = snapshot::offline(WeatherSnapshot{}, 7, "上海", "2026-12-11");
  CHECK(w.city == "上海" && w.nowTemp == "--" && w.date == "2026-12-11" && !w.lunar.empty());
  // The snapshot keeps its download day.
  CHECK(std::string(s.date) == "2026-12-11" && std::string(s.message) == "中新：要闻");
}

TEST(offline_weather_draws_dashes_without_icons) {
  WeatherSnapshot s{};
  snapshot::store(s, downloaded("2026-12-11"), 1765440000, 7);
  for (const char* today : {"2026-12-12", "2026-12-20"}) {
    const WeatherData w = snapshot::offline(s, 7, "北京", today);
    epd::Canvas clock(check::path("assets/fs").c_str()), only(check::path("assets/fs").c_str());
    ui::drawWeatherWithClock(clock, w, "0001");
    ui::drawWeatherOnly(only, w);
    for (epd::Canvas* c : {&clock, &only})
      CHECK(std::any_of(c->buffer(), c->buffer() + epd::kFrameBytes, [](uint8_t b) { return b != 0xff; }));
    // The "--" temperature is drawn (font32 has '-').
    WeatherData blank = w;
    blank.nowTemp.clear();
    epd::Canvas without(check::path("assets/fs").c_str());
    ui::drawWeatherWithClock(without, blank, "0001");
    CHECK(memcmp(clock.buffer(), without.buffer(), epd::kFrameBytes) != 0);
  }
}

TEST(power_screens_embedded_glyphs_cover_their_text) {
  epd::Canvas c("/nonexistent-font-directory");
  // Each 24 px cell of both lines must have ink: a glyph missing from the
  // embedded subset would leave its cell blank.
  auto cellsInked = [&](int x, int count) {
    const int y0 = (epd::kHeight - count * 24) / 2;
    for (int i = 0; i < count; ++i) {
      int ink = 0;
      for (int y = y0 + i * 24; y < y0 + i * 24 + 24; ++y)
        for (int px = x; px < x + 24; ++px) ink += !(c.buffer()[y * 16 + px / 8] & (0x80 >> (px % 8)));
      if (ink < 20) return false;
    }
    return true;
  };
  ui::drawLowBattery(c);
  CHECK(cellsInked(32, 4) && cellsInked(64, 9));
  ui::drawStorageFault(c);
  CHECK(cellsInked(32, 4) && cellsInked(64, 5));
}
