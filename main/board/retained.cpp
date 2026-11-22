#include "board/retained.h"

#include "config/validate.h"
#include "esp_attr.h"

namespace retained {
namespace {

constexpr uint32_t kVersion = 0x52455436;  // "RET6"; includes battery bar hysteresis

struct Slot {
  uint32_t version;
  RetainedState state;
  uint32_t checksum;
};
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
