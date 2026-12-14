#include "net/clock_drift.h"

namespace drift {

void anchor(ClockDrift& d, uint32_t ntpUnix, int64_t nowUs) {
  d.anchorUnix = ntpUnix;
  d.appliedUs = nowUs;
}

void forget(ClockDrift& d, int64_t nowUs) {
  d.anchorUnix = 0;
  d.appliedUs = nowUs;
}

bool learn(ClockDrift& d, int64_t stepUs, uint32_t ntpUnix, int64_t nowUs) {
  const uint32_t from = d.anchorUnix;
  anchor(d, ntpUnix, nowUs);
  if (!from || ntpUnix <= from) return false;
  const uint32_t interval = ntpUnix - from;
  if (interval < kMinLearnSeconds) return false;
  // The corrections since the anchor ran at d.ppm; the step is what was left.
  const int64_t measured = d.ppm + stepUs / static_cast<int64_t>(interval);
  if (measured > kMaxPpm || measured < -kMaxPpm) return false;
  d.ppm = d.samples ? static_cast<int32_t>((d.ppm + measured) / 2) : static_cast<int32_t>(measured);
  if (d.samples < UINT8_MAX) ++d.samples;
  return true;
}

int64_t correctionUs(ClockDrift& d, int64_t nowUs) {
  if (!d.ppm || !d.appliedUs || nowUs <= d.appliedUs) {
    d.appliedUs = nowUs;
    return 0;
  }
  const int64_t correction = (nowUs - d.appliedUs) * d.ppm / 1000000;
  d.appliedUs = nowUs - correction;
  return correction;
}

}  // namespace drift
