/*
 * EPD_2IN9D register sequences and LUT values adapted from Waveshare:
 * https://github.com/waveshareteam/e-Paper/blob/master/RaspberryPi_JetsonNano/c/lib/e-Paper/EPD_2in9d.c
 * Copyright (c) Waveshare. MIT License.
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#include <cstddef>
#include <cstring>

#include "epd/panel.h"

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#include "esp_log.h"
#else
#define RTC_DATA_ATTR
#endif

namespace epd {
namespace detail {

// Deep sleep clears the controller RAM. The last *completed* frame survives
// in RTC memory, including error/portal pages whose clock area is not digits.
struct DImageCache {
  uint32_t magic, checksum, partialCount, clockReady;
  uint8_t image[kFrameBytes];
};
constinit RTC_DATA_ATTR DImageCache dCache = {};
constexpr uint32_t kCacheMagic = 0x29445032;

uint32_t cacheChecksum() {
  uint32_t hash = 2166136261UL;
  const auto* bytes = reinterpret_cast<const uint8_t*>(&dCache.partialCount);
  for (size_t i = 0; i < sizeof(dCache) - offsetof(DImageCache, partialCount); ++i) {
    hash ^= bytes[i];
    hash *= 16777619UL;
  }
  return hash;
}

bool cacheValid() {
  return dCache.magic == kCacheMagic &&
         dCache.partialCount < Epd2in9dPanel::kFullRefreshEvery && dCache.clockReady <= 1 &&
         dCache.checksum == cacheChecksum();
}

}  // namespace detail

namespace {
using detail::dCache;
using detail::cacheValid;
using detail::cacheChecksum;
using detail::kCacheMagic;

constexpr uint32_t kRefreshWaitMs = 8000;
// Longest pause between BUSY polls when the bus can sleep until BUSY is ready.
// Same bound as the earlier Arduino light-sleep wait; a missed GPIO wake
// costs at most this much extra time with the panel powered.
constexpr uint32_t kBusySliceMs = 20;
// PFS (0x03), bits 5:4: 00 = one frame (reset default), 11 = four.
// Use the controller's longer VDH/VDL power-off sequence on the always-
// powered Board1. A delay AFTER POWER_OFF cannot extend this internal phase.
// Reference: Waveshare 2.9inch e-Paper (D) specification, printed page 27.
constexpr uint8_t kPowerOffFourFrames = 0x30;
uint8_t rowBuffer[kFrameBytes];

}  // namespace

bool Epd2in9dPanel::hasClockFrame() const { return cacheValid() && dCache.clockReady == 1; }

Epd2in9dPanel::ClockRefresh Epd2in9dPanel::prepareClockFrame(uint8_t* frame) const {
  if (!hasClockFrame()) return ClockRefresh::Recover;
  memcpy(frame, dCache.image, sizeof(dCache.image));
  return dCache.partialCount >= kFullRefreshEvery - 1 ? ClockRefresh::Full : ClockRefresh::Partial;
}

bool Epd2in9dPanel::confirmClockFrame() {
  if (!lastFullCompleted_ || busyTimedOut_ || !cacheValid()) return false;
  dCache.magic = 0;
  dCache.clockReady = 1;
  dCache.checksum = cacheChecksum();
  dCache.magic = kCacheMagic;
  return true;
}

void Epd2in9dPanel::invalidateCache() {
  dCache.magic = 0;
  initialized_ = imagePending_ = lastFullCompleted_ = false;
}

bool Epd2in9dPanel::waitReady(uint32_t timeoutMs, bool ignorePreviousTimeout) {
  if (busyTimedOut_ && !ignorePreviousTimeout) return false;
  if (ignorePreviousTimeout) busyTimedOut_ = false;
  const uint32_t started = bus_.millis();
  while (bus_.millis() - started < timeoutMs) {
    bus_.command(0x71);  // GET_STATUS refreshes BUSY
    if (bus_.busyHigh()) {
      // BUSY may assert late; a single early HIGH must not certify completion.
      bus_.delayMs(20);
      bus_.command(0x71);
      if (bus_.busyHigh()) return true;
    }
    if (bus_.millis() - started >= timeoutMs) break;
    // Board1 light-sleeps here until BUSY reads ready (bounded slice); the
    // GET_STATUS poll, 20 ms re-check and timeout above are unchanged.
    bus_.waitBusy(true, kBusySliceMs);
  }
  busyTimedOut_ = true;
  invalidateCache();
  return false;
}

void Epd2in9dPanel::init(bool partial, PartialDrive drive) {
  busyTimedOut_ = false;
  initialized_ = imagePending_ = lastFullCompleted_ = false;
  partialMode_ = partial;
  const bool overridePower = partial && drive == PartialDrive::Reference;
  // Refuse unsafe partial work before RESET/POWER_ON; the caller rebuilds a
  // normal full frame instead.
  if (partial && (!cacheValid() || dCache.partialCount >= kFullRefreshEvery - 1)) return;
  for (unsigned i = 0; i < 3; ++i) {
    bus_.setReset(true);
    bus_.delayMs(20);
    bus_.setReset(false);
    bus_.delayMs(2);
  }
  bus_.setReset(true);
  bus_.delayMs(20);
  if (overridePower) {
    bus_.send(0x01, {0x03, 0x00, 0x2b, 0x2b, 0x03});  // power setting
    bus_.send(0x06, {0x17, 0x17, 0x17});              // booster soft start
  }
  bus_.command(0x04);  // power on
  bus_.delayMs(10);
  if (!waitReady(kRefreshWaitMs)) return;
  bus_.send(0x00, {static_cast<uint8_t>(partial ? 0xbf : 0x1f)});
  if (partial) bus_.send(0x30, {0x3a});
  bus_.send(0x61, {0x80, 0x01, 0x28});  // 128 x 296
  if (overridePower) bus_.send(0x82, {0x12});
  bus_.send(0x50, {0x97});
  if (partial) {
    const uint8_t transitions[] = {0x00, 0x00, 0x80, 0x40, 0x00};
    for (unsigned table = 0; table < 5; ++table) {
      const uint8_t head[] = {transitions[table], 0x19, 0x01, 0x00, 0x00, 0x01};
      bus_.command(static_cast<uint8_t>(0x20 + table));
      bus_.data(head, sizeof(head));
      bus_.repeat(0, table == 0 ? 38 : 36);
    }
    // Reset/deep sleep lost BOTH image planes. Restore the last completed
    // frame into both without refreshing; the window transfer then changes
    // only the new pixels.
    if (cacheValid()) {
      for (int y = kHeight - 1, n = 0; y >= 0; --y, n += 16) memcpy(rowBuffer + n, dCache.image + y * 16, 16);
      for (uint8_t cmd : {uint8_t(0x10), uint8_t(0x13)}) {
        bus_.command(cmd);
        bus_.data(rowBuffer, kFrameBytes);
      }
    }
  }
  initialized_ = true;
}

void Epd2in9dPanel::transfer(int x0, int x1, int y0, int y1, const uint8_t* frame, bool partial) {
  if (busyTimedOut_ || !frame || x0 < 0 || x1 >= kWidth || y0 < 0 || y1 >= kHeight || x1 < x0 ||
      y1 < y0)
    return;
  x0 &= ~7;  // hardware windows are byte aligned
  x1 |= 7;
  if (!initialized_ || partial != partialMode_ || imagePending_) return;
  if (partial && (!cacheValid() || dCache.partialCount >= kFullRefreshEvery - 1)) {
    initialized_ = false;
    return;
  }
  imagePending_ = true;
  lastFullCompleted_ = false;
  pendingCount_ = partial ? dCache.partialCount + 1 : 0;
  pendingClockReady_ = partial ? dCache.clockReady : 0;
  dCache.magic = 0;  // a reset/timeout before refresh must not certify new data
  if (partial) {
    bus_.command(0x91);  // partial in
    // The framebuffer follows descending gate rows; the controller ascending.
    const int panelY0 = kHeight - 1 - y1, panelY1 = kHeight - 1 - y0;
    bus_.send(0x90, {uint8_t(x0), uint8_t(x1), uint8_t(panelY0 >> 8), uint8_t(panelY0),
                     uint8_t(panelY1 >> 8), uint8_t(panelY1), uint8_t(0x28)});
  } else {
    bus_.command(0x10);
    bus_.repeat(0, kFrameBytes);
  }
  bus_.command(0x13);
  const size_t bytes = static_cast<size_t>(x1 - x0 + 1) / 8;
  size_t n = 0;
  for (int y = y1; y >= y0; --y) {
    const uint8_t* src = frame + y * 16 + x0 / 8;
    memcpy(rowBuffer + n, src, bytes);
    memcpy(dCache.image + y * 16 + x0 / 8, src, bytes);
    n += bytes;
  }
  bus_.data(rowBuffer, n);
}

void Epd2in9dPanel::refresh() {
  if (busyTimedOut_ || !initialized_ || !imagePending_) return;
  bus_.command(0x12);  // display refresh
  bus_.delayMs(10);
  const bool completed = waitReady(kRefreshWaitMs);
  if (completed && imagePending_) {
    dCache.partialCount = pendingCount_;
    dCache.clockReady = pendingClockReady_;
    dCache.checksum = cacheChecksum();
    dCache.magic = kCacheMagic;
    lastFullCompleted_ = !partialMode_;
  } else {
    dCache.magic = 0;
  }
  imagePending_ = false;
}

void Epd2in9dPanel::displayFull(const uint8_t* frame) {
  transfer(0, kWidth - 1, 0, kHeight - 1, frame, false);
  refresh();
}

void Epd2in9dPanel::displayPartial(int x0, int x1, int y0, int y1, const uint8_t* frame) {
  transfer(x0, x1, y0, y1, frame, true);
  refresh();
}

bool Epd2in9dPanel::sleep() {
  const bool operationTimedOut = busyTimedOut_;
  bool ok = true;
  if (operationTimedOut) {
    bus_.setReset(false);
    bus_.delayMs(10);
    bus_.setReset(true);
    bus_.delayMs(10);
  }
  if (!waitReady(operationTimedOut ? 500 : kRefreshWaitMs, true)) ok = false;
  bus_.send(0x50, {0xf7});  // border floating
  // Set it here on EVERY shutdown, not only during init: fault recovery
  // resets the controller and would otherwise restore the one-frame default.
  bus_.send(0x03, {kPowerOffFourFrames});
#if defined(ESP_PLATFORM)
  const bool busyBeforeOff = bus_.busyHigh();
  const uint32_t offStarted = bus_.millis();
#endif
  bus_.command(0x02);       // power off
  bus_.delayMs(10);
#if defined(ESP_PLATFORM)
  const bool busyAfterOff = bus_.busyHigh();
#endif
  if (!waitReady(2000, true)) ok = false;
  // Board1 is USB powered: keep the logic in POWER_OFF standby for the
  // static-darkening comparison. The analogue drive is still powered OFF.
  // On any fault, retain the original best-effort deep-sleep fallback.
  const bool deepSleep = idleMode_ == IdleMode::DeepSleep || operationTimedOut || !ok;
#if defined(ESP_PLATFORM)
  ESP_LOGI("epd_2in9d", "[EPD OFF] pfs=0x%02x busy=%d/%d/%d elapsed=%lums ok=%d prior_fault=%d idle=%s",
           kPowerOffFourFrames, busyBeforeOff, busyAfterOff, bus_.busyHigh(),
           static_cast<unsigned long>(bus_.millis() - offStarted), ok, operationTimedOut,
           deepSleep ? "deep-sleep" : "power-off-standby");
#endif
  if (deepSleep) bus_.send(0x07, {0xa5});
  bus_.delayMs(10);
  busyTimedOut_ = operationTimedOut || !ok;
  if (busyTimedOut_) invalidateCache();
  initialized_ = false;
  return !busyTimedOut_;
}

}  // namespace epd
