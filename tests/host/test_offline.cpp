#include "check.h"
#include "net/offline_policy.h"
#include "ui/power_screens.h"
#include <algorithm>
#include <cstring>

using wifi::ConnectStatus;

TEST(offline_only_completed_absent_scan_can_sleep) {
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

TEST(offline_five_minutes_clock_and_final_sleep) {
  offline::State s;
  // An unsynchronized epoch is sufficient: no NTP required to retry.
  offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, 5);
  CHECK(s.retryAt == 305);
  for (uint32_t now = 5; now < 305; ++now) {
    CHECK(!offline::retryDue(s, now));
    CHECK(offline::nextSleep(s, now, true, 60) == std::min(305U - now, 60U));
    CHECK(offline::nextSleep(s, now, false, 60) == 305U - now);
  }
  CHECK(offline::retryDue(s, 305));
  offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, 305);
  CHECK(s.mode == offline::Mode::ButtonSleep);
  CHECK(!offline::retryDue(s, 100000));
  CHECK(offline::remaining(s, 100000) == 0);
  // Cold reboot resets the RTC policy, rather than preserving a dead network lockout.
  s = {};
  CHECK(s.mode == offline::Mode::Normal);
}

TEST(offline_retry_deadline_wrap_and_clock_frame_loss) {
  offline::State s;
  offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, UINT32_MAX - 100);
  CHECK(offline::remaining(s, UINT32_MAX - 100) == 300);
  CHECK(offline::remaining(s, 198) == 1);
  CHECK(offline::retryDue(s, 199));
  CHECK(offline::nextSleep(s, 198, true, 61) == 1);
  CHECK(offline::nextSleep(s, 198, false, 61) == 1);
}

TEST(offline_manual_reconnect_portal_and_release) {
  CHECK(offline::afterManualConnection(ConnectStatus::Connected) == offline::ManualAction::FetchWeather);
  for (auto status : {ConnectStatus::NetworkNotFound, ConnectStatus::AuthFailed, ConnectStatus::IpTimeout,
                      ConnectStatus::Timeout, ConnectStatus::DriverError})
    CHECK(offline::afterManualConnection(status) == offline::ManualAction::OpenPortal);
  offline::State s{offline::Mode::ButtonSleep, 0};
  CHECK(offline::onWake(s, 999999, true) == offline::WakeAction::Reconnect);
  CHECK(offline::onWake(s, 999999, false) == offline::WakeAction::Rearm);
  offline::recordAutomatic(s, ConnectStatus::Cancelled, 1000000);
  CHECK(s.mode == offline::Mode::ButtonSleep);
}

TEST(offline_retry_crosses_weather_window_and_midnight) {
  offline::State s;
  const uint32_t at = 23 * 3600 + 58 * 60;
  offline::recordAutomatic(s, ConnectStatus::NetworkNotFound, at);
  CHECK(offline::onWake(s, 24 * 3600, false) == offline::WakeAction::WaitRetry);
  CHECK(offline::onWake(s, 24 * 3600 + 60, false) == offline::WakeAction::WaitRetry);
  CHECK(offline::onWake(s, 24 * 3600 + 180, false) == offline::WakeAction::RetryNow);
  CHECK(offline::nextSleep(s, at + 299, false, 60) == 1);
}

TEST(offline_sleep_screen_embedded_and_centered) {
  epd::Canvas c("/nonexistent-font-directory");
  ui::drawSleeping(c);
  int ink = 0;
  for (int y = 0; y < epd::kHeight; ++y) {
    for (int x = 0; x < epd::kWidth; ++x) {
      const bool black = !(c.buffer()[y * 16 + x / 8] & (0x80 >> (x % 8)));
      if (!black) continue;
      ++ink;
      CHECK(x >= 40 && x < 88);
      CHECK(y >= 64 && y < 232);
    }
  }
  CHECK(ink > 1000 && ink < 6000);
  ui::drawReconnecting(c);
  CHECK(std::any_of(c.buffer(), c.buffer() + epd::kFrameBytes, [](uint8_t b) { return b != 0xff; }));
  ui::drawConnectedWeatherFailed(c);
  CHECK(std::any_of(c.buffer(), c.buffer() + epd::kFrameBytes, [](uint8_t b) { return b != 0xff; }));
}
