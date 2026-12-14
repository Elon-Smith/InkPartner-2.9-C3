#include "board/retained.h"

#include "config/validate.h"
#include "esp_attr.h"

namespace retained {
namespace {

constexpr uint32_t kVersion = 0x52455442;  // "RETB" (11); adds drift, weatherDay, offline Away

struct Slot {
  uint32_t version;
  RetainedState state;
  uint32_t checksum;
};
#if defined(ESP_PLATFORM)
// The layout is the format. A different size under the same kVersion would
// let one build read another build's state after a deep-sleep wake: when
// this fails, give kVersion a new value and update the size with it.
static_assert(sizeof(Slot) == 928, "RetainedState changed: bump kVersion and this size together");
#endif
// constinit: must never be re-initialised by a constructor on deep-sleep wakes.
constinit RTC_DATA_ATTR Slot slot{};

uint32_t checksum() { return validate::fnv1a(&slot.state, sizeof(slot.state)); }

}  // namespace

bool load(bool deepSleepWake) {
  if (deepSleepWake && slot.version == kVersion && slot.checksum == checksum()) return true;
  slot = Slot{};
  slot.state.forceWeather = true;
  slot.version = kVersion;
  save();
  return false;
}

RetainedState& state() { return slot.state; }

void save() { slot.checksum = checksum(); }

}  // namespace retained
