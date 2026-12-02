// HINK-E029A01 ("wx29") protocol, unchanged from the original Duck_EPD driver.
#include <cstring>

#include "epd/panel.h"

#if defined(ESP_PLATFORM)
#include "esp_log.h"
#endif

namespace epd {
namespace {

constexpr uint8_t kGateVoltage[] = {0x03, 0xea};
constexpr uint8_t kDriverOutput[] = {0x01, 0x27, 0x01, 0x00};  // 296 gates
constexpr uint8_t kSoftStart[] = {0x0c, 0xd7, 0xd6, 0x9d};
constexpr uint8_t kVcom[] = {0x2c, 0xa8};
constexpr uint8_t kDummyLine[] = {0x3a, 0x01};
constexpr uint8_t kGateTime[] = {0x3b, 0x08};
constexpr uint8_t kEntryMode[] = {0x11, 0x01};  // X increment, Y decrement

constexpr uint8_t kLutFull[31] = {
    0x32, 0x02, 0x02, 0x01, 0x11, 0x12, 0x12, 0x22, 0x22, 0x66, 0x69, 0x69, 0x59, 0x58, 0x99, 0x99,
    0x88, 0x00, 0x00, 0x00, 0x00, 0xF8, 0xB4, 0x13, 0x51, 0x35, 0x51, 0x51, 0x19, 0x01, 0x00};
constexpr uint8_t kLutPartial[31] = {
    0x32, 0x10, 0x18, 0x18, 0x08, 0x18, 0x18, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x13, 0x14, 0x44, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

constexpr uint32_t kShortWaitMs = 200;
constexpr uint32_t kRefreshWaitMs = 8000;
// After RST is released the controller ignores commands until its own reset
// has finished; BUSY may not be raised yet at that instant. The reference
// driver (Waveshare EPD_2IN9 V1) waits 200 ms. Sending the LUT too early left
// A01 refreshing with no valid waveform: a short "update" that stayed white
// with ghosting, or no visible change at all (2026-12-01, Board1 COM23).
constexpr uint32_t kResetSettleMs = 200;

uint8_t windowBuffer[kFrameBytes];

}  // namespace

bool Wx29Panel::waitReady(uint32_t timeoutMs, bool ignorePreviousTimeout) {
  if (busyTimedOut_ && !ignorePreviousTimeout) return false;
  if (ignorePreviousTimeout) busyTimedOut_ = false;
  const uint32_t started = bus_.millis();
  while (bus_.millis() - started < timeoutMs) {
    if (!bus_.busyHigh()) return true;
    busySeen_ = true;
    if (bus_.millis() - started >= timeoutMs) break;
    bus_.delayMs(2);
  }
  busyTimedOut_ = true;
  return false;
}

void Wx29Panel::writeTable(const uint8_t* table, size_t length) {
  waitReady(kShortWaitMs);
  bus_.command(table[0]);
  bus_.data(table + 1, length - 1);
}

void Wx29Panel::reset() {
  busyTimedOut_ = false;
  bus_.setReset(false);
  bus_.delayMs(10);
  bus_.setReset(true);
  bus_.delayMs(kResetSettleMs);
  waitReady(kShortWaitMs);
  writeTable(kGateVoltage, sizeof(kGateVoltage));
  writeTable(kDriverOutput, sizeof(kDriverOutput));
  writeTable(kSoftStart, sizeof(kSoftStart));
  writeTable(kVcom, sizeof(kVcom));
  writeTable(kDummyLine, sizeof(kDummyLine));
  writeTable(kGateTime, sizeof(kGateTime));
  writeTable(kEntryMode, sizeof(kEntryMode));
  bus_.send(0x22, {0xc0});  // power on
  bus_.command(0x20);
}

void Wx29Panel::initFull() {
  reset();
  writeTable(kLutFull, sizeof(kLutFull));
}

void Wx29Panel::initPartial() {
  reset();
  writeTable(kLutPartial, sizeof(kLutPartial));
  bus_.send(0x22, {0xc0});
  bus_.command(0x20);
}

void Wx29Panel::setRamArea(uint8_t x0Byte, uint8_t x1Byte, uint16_t yStart, uint16_t yEnd) {
  const uint8_t x[] = {0x44, x0Byte, x1Byte};
  const uint8_t y[] = {0x45, uint8_t(yStart % 256), uint8_t(yStart / 256), uint8_t(yEnd % 256),
                       uint8_t(yEnd / 256)};
  writeTable(x, sizeof(x));
  writeTable(y, sizeof(y));
}

void Wx29Panel::setRamPointer(uint8_t xByte, uint16_t y) {
  const uint8_t x[] = {0x4e, xByte};
  const uint8_t yp[] = {0x4f, uint8_t(y % 256), uint8_t(y / 256)};
  writeTable(x, sizeof(x));
  writeTable(yp, sizeof(yp));
}

void Wx29Panel::writeRam(const uint8_t* frame, size_t offset, size_t bytesPerRow, size_t rows) {
  waitReady(kShortWaitMs);
  size_t n = 0;
  for (size_t row = 0; row < rows; row++) {
    memcpy(windowBuffer + n, frame + offset + row * (kWidth / 8), bytesPerRow);
    n += bytesPerRow;
  }
  bus_.command(0x24);
  bus_.data(windowBuffer, n);
}

void Wx29Panel::update() {
  bus_.send(0x22, {0x04});
  bus_.command(0x20);
}

void Wx29Panel::displayFull(const uint8_t* frame) {
  // The panel's RAM Y counter runs downwards from gate 295.
  setRamPointer(0, kHeight - 1);
  setRamArea(0, (kWidth - 1) / 8, kHeight - 1, 0);
  writeRam(frame, 0, kWidth / 8, kHeight);
  update();
  busySeen_ = false;
  const uint32_t started = bus_.millis();
  const bool done = waitReady(kRefreshWaitMs);
#if defined(ESP_PLATFORM)
  // BUSY low = ready, so a controller that ignored the frame (no clock, bad
  // SPI signal, unpowered panel) looks like an instant success. A real full
  // waveform keeps BUSY high for about a second.
  if (!busySeen_)
    ESP_LOGW("epd_wx29", "full refresh: BUSY never asserted (%lums); panel did not run the update",
             static_cast<unsigned long>(bus_.millis() - started));
  else
    ESP_LOGI("epd_wx29", "full refresh: BUSY %lums", static_cast<unsigned long>(bus_.millis() - started));
#else
  (void)started;
#endif
  if (!done) return;
  // Reload the same image so the next differential update starts from it.
  setRamPointer(0, kHeight - 1);
  writeRam(frame, 0, kWidth / 8, kHeight);
}

void Wx29Panel::displayPartial(int x0, int x1, int y0, int y1, const uint8_t* frame) {
  unsigned bytes = static_cast<unsigned>(x1 - x0);
  if (bytes % 8) bytes += 8 - bytes % 8;
  bytes /= 8;
  const unsigned rows = static_cast<unsigned>(y1 - y0 + 1);
  const size_t offset = static_cast<size_t>(y0) * (kWidth / 8) + x0 / 8;
  const uint16_t panelStart = static_cast<uint16_t>(kHeight - 1 - y1);
  const uint16_t panelEnd = static_cast<uint16_t>(kHeight - 1 - y0);
  setRamArea(static_cast<uint8_t>(x0 / 8), static_cast<uint8_t>(x1 / 8), panelEnd, panelStart);
  setRamPointer(static_cast<uint8_t>(x0 / 8), panelEnd);
  writeRam(frame, offset, bytes, rows);
  update();
}

bool Wx29Panel::sleep() {
  const bool operationTimedOut = busyTimedOut_;
  bool ok = true;
  // A stalled refresh must not leave the charge pumps running: reset first.
  if (operationTimedOut) {
    bus_.setReset(false);
    bus_.delayMs(10);
    bus_.setReset(true);
    bus_.delayMs(10);
  }
  if (!waitReady(operationTimedOut ? 500 : kRefreshWaitMs, true)) ok = false;
  bus_.send(0x10, {0x01});  // deep sleep mode 1 keeps RAM
  busyTimedOut_ = operationTimedOut || !ok;
  return !busyTimedOut_;
}

}  // namespace epd
