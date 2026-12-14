#pragma once
#include <cstdint>
#include "net/connection_result.h"

namespace offline {

// The saved network was not found by a completed scan: recheck after five
// minutes (a router rebooting), then once an hour for as long as it takes.
// The device keeps its clock and pages meanwhile; nothing waits for a press.
enum class Mode : uint8_t { Normal, RetryPending, Away };
struct State {
  Mode mode = Mode::Normal;
  uint32_t retryAt = 0;
};
constexpr uint32_t kRetrySeconds = 300;
constexpr uint32_t kAwaySeconds = 3600;
// Longest wait that can be scheduled in Away: the hour, moved on to the start
// of the weather hours by the caller (at most a day later).
constexpr uint32_t kAwayMaxSeconds = kAwaySeconds + 24 * 3600;

// now is the RTC-backed system clock, even before its epoch is synchronized.
// No time correction occurs while the radio is off.
void recordAutomatic(State& state, wifi::ConnectStatus result, uint32_t now);
uint32_t remaining(const State& state, uint32_t now);
bool retryDue(const State& state, uint32_t now);
uint32_t nextSleep(const State& state, uint32_t now, bool validClockFrame, uint32_t untilMinute);

}  // namespace offline
