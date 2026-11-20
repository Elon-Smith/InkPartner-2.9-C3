#pragma once
#include <cstdint>
#include "net/connection_result.h"

namespace offline {

enum class Mode : uint8_t { Normal, RetryPending, ButtonSleep };
struct State {
  Mode mode = Mode::Normal;
  uint32_t retryAt = 0;
};
constexpr uint32_t kRetrySeconds = 300;

// now is the RTC-backed system clock, even before its epoch is synchronized.
// No time correction occurs while the radio is off in RetryPending.
void recordAutomatic(State& state, wifi::ConnectStatus result, uint32_t now);
uint32_t remaining(const State& state, uint32_t now);
bool retryDue(const State& state, uint32_t now);
uint32_t nextSleep(const State& state, uint32_t now, bool validClockFrame, uint32_t untilMinute);

enum class ManualAction : uint8_t { FetchWeather, OpenPortal };
constexpr ManualAction afterManualConnection(wifi::ConnectStatus result) {
  return result == wifi::ConnectStatus::Connected ? ManualAction::FetchWeather : ManualAction::OpenPortal;
}
enum class WakeAction : uint8_t { Normal, WaitRetry, RetryNow, Reconnect, Rearm };
// Intentionally independent of weather hours, trusted epoch and API backoff.
WakeAction onWake(const State& state, uint32_t now, bool gpioWake);

}  // namespace offline
