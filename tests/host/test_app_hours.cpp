// Update-hours scenarios for the real app_main, reusing the fakes of
// tests/host/test_app_flow.cpp (linked into the same app_tests executable).
// From the 2026-11-10 secondary audit (F5).
#include "check.h"
#include "board/retained.h"
#include "config/app_config.h"
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace appfake {
struct Sleep { uint32_t seconds; bool button; };
extern RetainedState state;
extern AppConfig cfg;
extern uint32_t now;
extern int connects, fetches, portals, clockDraws, mounts;
extern bool fetchOk;
extern std::deque<wifi::ConnectStatus> connections;
void init();
Sleep run();
}  // namespace appfake

// Weather-only layout (showtime=0) outside the update hours, with the
// interval already due. Nothing can be done until the window opens.
TEST(app_weather_only_outside_hours_sleeps_until_window) {
  using namespace appfake;
  init();
  cfg.showTime = state.showTime = 0;
  cfg.startHour = state.startHour = 7;
  cfg.endHour = state.endHour = 22;
  state.clockFrameReady = false;
  state.forceWeather = false;
  const uint32_t day = now - (now - 1700006400) % 86400;  // fake local midnight
  now = day + 2 * 3600;                                    // 02:00
  state.nextWeather = now - 60;                            // interval passed
  int wakes = 0;
  while (now < day + 7 * 3600 && wakes < 1000) {
    const auto sleep = run();
    ++wakes;
    CHECK(!sleep.button);
    now += sleep.seconds ? sleep.seconds : 1;
  }
  std::printf("  wakes between 02:00 and 07:00: %d (connects=%d mounts=%d)\n", wakes, connects, mounts);
  CHECK(connects == 0 && mounts == 0);
  CHECK(wakes <= 12);  // was 300 wakes (60 s cadence) before the fix
}

// Same situation with the clock shown: minute wakes are required anyway, but
// no radio/filesystem work may happen outside the hours.
TEST(app_clock_outside_hours_stays_radio_free) {
  using namespace appfake;
  init();
  cfg.startHour = state.startHour = 7;
  cfg.endHour = state.endHour = 22;
  state.forceWeather = false;
  const uint32_t day = now - (now - 1700006400) % 86400;
  now = day + 2 * 3600;
  state.nextWeather = now - 60;
  for (int i = 0; i < 30; ++i) {
    const auto sleep = run();
    CHECK(!sleep.button && sleep.seconds > 0 && sleep.seconds <= 62);
    now += sleep.seconds;
  }
  CHECK(connects == 0 && mounts == 0 && clockDraws == 30);
}
