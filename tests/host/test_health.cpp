// The record that survives resets (panel left active, pending fault,
// brownout count, low-battery stop) and the low-battery thresholds.
#include "board/battery_level.h"
#include "board/health.h"
#include "check.h"

TEST(health_record_tracks_an_unfinished_panel_session) {
  health::begin(true);
  uint8_t model = 99;
  CHECK(!health::panelLeftActive(model));
  health::panelBusy(10);
  health::begin(false);  // a later boot that is not a power-on keeps the record
  CHECK(health::panelLeftActive(model) && model == 10);
  health::panelIdle();
  CHECK(!health::panelLeftActive(model));
  health::panelBusy(0);
  health::begin(true);  // power loss clears everything
  CHECK(!health::panelLeftActive(model));
}

TEST(health_pending_fault_is_taken_once_and_rejects_garbage) {
  health::begin(true);
  CHECK(health::takePending() == health::Fault::None);
  health::setPending(health::Fault::WakeTimeout);
  CHECK(health::takePending() == health::Fault::WakeTimeout);
  CHECK(health::takePending() == health::Fault::None);
  health::setPending(health::Fault::Count);  // not a fault
  CHECK(health::takePending() == health::Fault::None);
  health::setPending(health::Fault::Panic);
  health::begin(true);
  CHECK(health::takePending() == health::Fault::None);
}

TEST(health_brownouts_count_until_cleared_and_low_battery_persists) {
  health::begin(true);
  CHECK(health::noteBrownout() == 1);
  CHECK(health::noteBrownout() == 2);
  health::begin(false);
  CHECK(health::noteBrownout() == 3);
  health::clearBrownouts();
  CHECK(health::noteBrownout() == 1);
  CHECK(!health::lowBattery());
  health::setLowBattery(true);
  health::begin(false);
  CHECK(health::lowBattery());
  health::setLowBattery(false);
  CHECK(!health::lowBattery());
  for (auto f : {health::Fault::WakeTimeout, health::Fault::Panic, health::Fault::Watchdog, health::Fault::Brownout,
                 health::Fault::PanelTimeout, health::Fault::Filesystem, health::Fault::LowBattery})
    CHECK(health::name(f)[0] != 'n');
}

TEST(battery_low_stop_has_hysteresis_and_ignores_invalid_readings) {
  using battery::tooLow;
  CHECK(!tooLow(true, 3300, false));
  CHECK(tooLow(true, 3299, false));
  // Once stopped it resumes only above the higher threshold.
  CHECK(tooLow(true, 3449, true));
  CHECK(!tooLow(true, 3450, true));
  CHECK(!tooLow(true, 4100, true));
  // A clipped or failed divider is not a cell voltage: never stop on it.
  CHECK(!tooLow(false, 0, false));
  CHECK(!tooLow(false, 0, true));
  static_assert(battery::kLowStopMv > battery::kEmptyMv && battery::kLowResumeMv > battery::kLowStopMv);
}
