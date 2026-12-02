#include "board/health.h"

#if __has_include("esp_attr.h")
#include "esp_attr.h"
#endif
#ifndef RTC_NOINIT_ATTR
#define RTC_NOINIT_ATTR
#endif

namespace health {
namespace {

constexpr uint32_t kMagic = 0x31485049;    // "IPH1"
constexpr uint32_t kPendingTag = 0xfa170000;

struct Record {
  uint32_t magic;
  uint8_t panelActive;
  uint8_t panelModel;
  uint8_t brownouts;
  uint8_t lowBattery;
  uint32_t check;
};
RTC_NOINIT_ATTR Record record;
// Separate from the record so a write from the watchdog's task can never
// collide with the main task re-sealing the record.
RTC_NOINIT_ATTR uint32_t pendingWord;

uint32_t checksum(const Record& r) {
  return ((r.magic * 31u + r.panelActive) * 31u + r.panelModel) * 31u + r.brownouts * 131u + r.lowBattery * 7u +
         0x5a5a5a5au;
}
void seal() { record.check = checksum(record); }
bool valid() { return record.magic == kMagic && record.check == checksum(record); }
void reset() {
  record = Record{kMagic, 0, 0, 0, 0, 0};
  seal();
}

}  // namespace

const char* name(Fault fault) {
  switch (fault) {
    case Fault::WakeTimeout: return "wake_timeout";
    case Fault::Panic: return "panic";
    case Fault::Watchdog: return "wdt";
    case Fault::Brownout: return "brownout";
    case Fault::PanelTimeout: return "panel";
    case Fault::Filesystem: return "fs";
    case Fault::LowBattery: return "lowbat";
    default: return "none";
  }
}

void begin(bool powerOn) {
  if (powerOn || !valid()) {
    reset();
    pendingWord = 0;
  }
}

void panelBusy(uint8_t model) {
  record.panelActive = 1;
  record.panelModel = model;
  seal();
}

void panelIdle() {
  record.panelActive = 0;
  seal();
}

bool panelLeftActive(uint8_t& model) {
  if (!valid() || !record.panelActive) return false;
  model = record.panelModel;
  return true;
}

void setPending(Fault fault) { pendingWord = kPendingTag | static_cast<uint8_t>(fault); }

Fault takePending() {
  const uint32_t word = pendingWord;
  pendingWord = 0;
  if ((word & 0xffff0000u) != kPendingTag) return Fault::None;
  const uint8_t fault = static_cast<uint8_t>(word & 0xff);
  return fault < static_cast<uint8_t>(Fault::Count) ? static_cast<Fault>(fault) : Fault::None;
}

uint8_t noteBrownout() {
  if (record.brownouts < 255) ++record.brownouts;
  seal();
  return record.brownouts;
}

void clearBrownouts() {
  if (!record.brownouts) return;
  record.brownouts = 0;
  seal();
}

bool lowBattery() { return valid() && record.lowBattery; }

void setLowBattery(bool on) {
  record.lowBattery = on ? 1 : 0;
  seal();
}

}  // namespace health
