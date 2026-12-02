#pragma once
#include <cstdint>

namespace button {
enum class Event : uint8_t { None, Short, Long };
enum class Context : uint8_t { Normal, Updating, Portal };

// Monotonic milliseconds; no GPIO, RTOS or wall-clock dependency.
class Detector {
 public:
  void reset(uint32_t now, bool low, bool gpioPress, bool suppressed) {
    rawLow_ = low; rawSince_ = downAt_ = now;
    down_ = gpioPress && !suppressed;
    fired_ = false; suppressed_ = suppressed;
  }
  Event sample(uint32_t now, bool low) {
    if (low != rawLow_) { rawLow_ = low; rawSince_ = now; }
    if (low && !down_ && now - rawSince_ >= 25) {
      down_ = true; downAt_ = rawSince_;
    }
    if (!low && now - rawSince_ >= 40) {
      const bool shortPress = down_ && !fired_ && !suppressed_;
      down_ = fired_ = suppressed_ = false;
      return shortPress ? Event::Short : Event::None;
    }
    if (low && down_ && !fired_ && !suppressed_ && now - downAt_ >= 3000) {
      fired_ = true;
      return Event::Long;
    }
    return Event::None;
  }
  bool unresolved() const { return (rawLow_ || down_) && !fired_ && !suppressed_; }
  bool settlingRelease() const { return !rawLow_ && (fired_ || suppressed_); }
  bool suppressRelease() const { return fired_ || suppressed_; }
 private:
  bool rawLow_ = false, down_ = false, fired_ = false, suppressed_ = false;
  uint32_t rawSince_ = 0, downAt_ = 0;
};

constexpr Event merge(Event pending, Event incoming, Context context) {
  if ((context == Context::Updating && incoming == Event::Short) ||
      (context == Context::Portal && incoming == Event::Long)) return pending;
  return static_cast<unsigned>(incoming) > static_cast<unsigned>(pending) ? incoming : pending;
}

// Short presses made while a page update runs, counted when several pages
// take turns (each one moves one more page once the refresh is done).
constexpr uint8_t kMaxQueued = 8;

struct Retained {
  bool waitingForRelease = false;
  Event pending = Event::None;
  uint8_t queued = 0;  // short presses beyond `pending`, replayed after sleep
  int64_t timerDeadlineUs = 0;  // RTC-backed gettimeofday, survives reboot
};
}  // namespace button
