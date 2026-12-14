#include "net/offline_policy.h"
#include <algorithm>

namespace offline {

void recordAutomatic(State& state, wifi::ConnectStatus result, uint32_t now) {
  if (result == wifi::ConnectStatus::Cancelled) return;
  if (result != wifi::ConnectStatus::NetworkNotFound) {
    state = {};
  } else if (state.mode == Mode::Normal) {
    state = {Mode::RetryPending, now + kRetrySeconds};
  } else {
    state = {Mode::Away, now + kAwaySeconds};
  }
}

uint32_t remaining(const State& state, uint32_t now) {
  if (state.mode == Mode::Normal) return 0;
  const int32_t left = static_cast<int32_t>(state.retryAt - now);
  // A surprising clock jump must not postpone the retry indefinitely.
  const uint32_t cap = state.mode == Mode::RetryPending ? kRetrySeconds : kAwayMaxSeconds;
  return left > 0 ? std::min(static_cast<uint32_t>(left), cap) : 0;
}

bool retryDue(const State& state, uint32_t now) {
  return state.mode != Mode::Normal && remaining(state, now) == 0;
}

uint32_t nextSleep(const State& state, uint32_t now, bool validClockFrame, uint32_t untilMinute) {
  const uint32_t left = remaining(state, now);
  return validClockFrame ? std::min(left, untilMinute) : left;
}

}  // namespace offline
