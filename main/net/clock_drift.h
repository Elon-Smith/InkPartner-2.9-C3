#pragma once
// Learned rate of the system clock between NTP syncs. Board1 keeps time on
// the ESP32-C3's internal RC slow clock (measured +550..+1600 ppm fast), so
// a device that stays offline drifts by minutes a day. The rate is measured
// from the step each NTP sync makes and taken off the clock on every wake.
// Plain data in the checksummed RTC slot: lost with the time on a reset.
// Pure C++ (host-tested).
#include <cstdint>

struct ClockDrift {
  int32_t ppm = 0;          // learned rate; positive: the clock runs fast
  uint32_t anchorUnix = 0;  // NTP time the next rate is measured from (0: none)
  int64_t appliedUs = 0;    // system time (us) the correction is up to date at (0: none)
  uint8_t samples = 0;      // rates measured so far (saturating)
};

namespace drift {

constexpr uint32_t kMinLearnSeconds = 2 * 3600;  // shorter intervals only re-anchor
constexpr int32_t kMaxPpm = 3000;                 // anything larger is not the RC clock

// NTP has just set a clock that was trusted before: `stepUs` is how far the
// device clock was ahead of NTP (device minus NTP), `ntpUnix` / `nowUs` the
// time right after. Measures the rate over the interval since the anchor
// (at least kMinLearnSeconds) and moves the anchor. True when a rate was
// measured and adopted.
bool learn(ClockDrift& d, int64_t stepUs, uint32_t ntpUnix, int64_t nowUs);
// NTP set a clock that was not trusted before: a new anchor, nothing learned.
void anchor(ClockDrift& d, uint32_t ntpUnix, int64_t nowUs);
// The clock was set from another source (HTTP Date, the phone): the learned
// rate is kept, but the next NTP step cannot be measured against it.
void forget(ClockDrift& d, int64_t nowUs);
// Microseconds to take off the clock for the time since the last correction.
// Call with the current system time; afterwards the caller shifts the clock.
int64_t correctionUs(ClockDrift& d, int64_t nowUs);

}  // namespace drift
