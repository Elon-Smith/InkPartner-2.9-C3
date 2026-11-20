#include "weather/backoff.h"

namespace backoff {
namespace {

using weather::Failure;

constexpr uint32_t kMaxBackoffSeconds = 24UL * 3600;
constexpr uint8_t kMaxFailures = 10;

bool blocking(uint8_t failure) {
  return failure == static_cast<uint8_t>(Failure::Configuration) ||
         failure == static_cast<uint8_t>(Failure::Permanent);
}

bool timed(uint8_t failure) {
  return failure == static_cast<uint8_t>(Failure::Transient) ||
         failure == static_cast<uint8_t>(Failure::RateLimited);
}

uint32_t deadline(uint32_t now, uint32_t delay) {
  return delay > UINT32_MAX - now ? UINT32_MAX : now + delay;
}

}  // namespace

bool weatherBlocked(WeatherBackoff& b, uint32_t configHash, bool timeValid, uint32_t now) {
  if (b.failureCount == 0) return false;
  if (b.configHash != configHash) {
    b = WeatherBackoff{};
    return false;
  }
  if (blocking(b.failureClass)) return true;
  if (!timeValid) return false;
  return static_cast<int32_t>(b.retryNotBefore - now) > 0;
}

void recordWeather(WeatherBackoff& b, Failure failure, uint32_t retryAfterSeconds,
                    uint32_t configHash, uint16_t sleepMinutes, uint32_t now) {
  if (failure == Failure::None) {
    b = WeatherBackoff{};
    return;
  }
  const uint8_t cls = static_cast<uint8_t>(failure);
  const bool same = b.failureCount > 0 && b.configHash == configHash &&
                    (b.failureClass == cls || (timed(cls) && timed(b.failureClass)));
  uint8_t count = same ? static_cast<uint8_t>(b.failureCount + 1) : 1;
  if (count > kMaxFailures) count = kMaxFailures;
  WeatherBackoff next;
  next.failureClass = cls;
  next.failureCount = count;
  next.configHash = configHash;
  if (blocking(cls)) {
    next.retryNotBefore = UINT32_MAX;
  } else {
    uint32_t delay = static_cast<uint32_t>(sleepMinutes) * 60U;
    if (delay < 1800U) delay = 1800U;
    for (int doublings = count - 1 > 5 ? 5 : count - 1; doublings > 0 && delay < kMaxBackoffSeconds;
         --doublings) {
      delay *= 2U;
      if (delay > kMaxBackoffSeconds) delay = kMaxBackoffSeconds;
    }
    const uint32_t limited = retryAfterSeconds > kMaxBackoffSeconds ? kMaxBackoffSeconds : retryAfterSeconds;
    if (delay < limited) delay = limited;
    next.retryNotBefore = deadline(now, delay);
  }
  b = next;
}

uint32_t networkRetrySeconds(uint8_t failures) {
  static const uint32_t seconds[] = {60, 120, 600, 3600};
  if (failures == 0) return 0;
  return seconds[(failures > 4 ? 4 : failures) - 1];
}

void recordNetworkFailure(NetworkRetry& r, bool timeValid, uint32_t now) {
  if (r.failures < 4) ++r.failures;
  r.dueUnix = timeValid ? now + networkRetrySeconds(r.failures) : 0;
}

}  // namespace backoff
