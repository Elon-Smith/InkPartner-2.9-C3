#pragma once
// Five-bar battery level (pure logic, host-tested).
//
// 0% is 3000 mV, the minimum voltage of InkScreen42 V1.5, whose TPS631000
// buck-boost DC-DC keeps the 3.3 V rail regulated down to that cell voltage.
// Each bar is 20%. The bar floors follow InkScreen42's lithium open-circuit
// curve (20/40/60/80% at 3741/3793/3884/4008 mV). That curve is not calibrated
// against a production cell, so the bars are an estimate.
#include <cstdint>

namespace battery {

constexpr uint16_t kEmptyMv = 3000;
// A reading strictly above kBarFloorMv[i] shows at least i + 1 bars.
constexpr uint16_t kBarFloorMv[5] = {kEmptyMv, 3741, 3793, 3884, 4008};
// A bar boundary only counts once the reading is this far past it, so ADC
// noise cannot make the icon alternate between two refreshes.
constexpr uint16_t kHysteresisMv = 20;
// Outside this range there is no cell, or the divider reads garbage.
constexpr uint16_t kMinValidMv = 2500, kMaxValidMv = 4500;

constexpr uint8_t barsAt(int millivolts) {
  uint8_t bars = 0;
  for (uint16_t floor : kBarFloorMv) bars += millivolts > floor ? 1 : 0;
  return bars;
}

// `shown`: what the RTC state recorded last time (0: nothing yet, else bars + 1).
constexpr uint8_t bars(uint16_t millivolts, uint8_t shown) {
  if (shown == 0 || shown > 6) return barsAt(millivolts);
  const uint8_t previous = static_cast<uint8_t>(shown - 1);
  const uint8_t up = barsAt(millivolts - kHysteresisMv), down = barsAt(millivolts + kHysteresisMv);
  if (up > previous) return up;
  if (down < previous) return down;
  return previous;
}

constexpr bool plausible(int millivolts) { return millivolts >= kMinValidMv && millivolts <= kMaxValidMv; }

// Low-battery stop. Below kLowStopMv (read without load, before the radio)
// the device shows a notice and stops using the radio and the panel, so a
// weak cell is not pulled into a brownout by the Wi-Fi transmit current and
// then drained by reset loops. It resumes once the reading is back above
// kLowResumeMv (on USB the divider reads the charger). Design values: the
// DC-DC's 3.00 V minimum plus margin; not yet checked on a discharged cell.
constexpr uint16_t kLowStopMv = 3300, kLowResumeMv = 3450;
// A reading that is not a cell voltage (clipped or failed divider) never
// stops the device: such a board must keep working.
constexpr bool tooLow(bool valid, int millivolts, bool wasLow) {
  return valid && millivolts < (wasLow ? kLowResumeMv : kLowStopMv);
}

}  // namespace battery
