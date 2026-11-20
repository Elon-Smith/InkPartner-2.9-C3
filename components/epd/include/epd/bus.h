#pragma once
// Transport and timing seam between the panel protocols and the hardware.
// The firmware uses SpiBus (spi_bus.h); host tests substitute a recorder.
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace epd {

class Bus {
public:
  virtual ~Bus() = default;
  // Each call is one chip-select frame.
  virtual void command(uint8_t cmd) = 0;
  virtual void data(const uint8_t* bytes, size_t count) = 0;
  virtual void repeat(uint8_t value, size_t count) = 0;
  virtual void setReset(bool high) = 0;
  virtual bool busyHigh() = 0;
  virtual void delayMs(uint32_t ms) = 0;
  virtual uint32_t millis() = 0;
  // Pause between BUSY polls for at most `maxMs`. An implementation may
  // return as soon as BUSY reads `level` (e.g. light sleep with a GPIO wake,
  // like GxEPD2's busy callback). The default is the original fixed 2 ms
  // poll interval, so recorded protocol traces are unchanged.
  virtual void waitBusy(bool level, uint32_t maxMs) {
    (void)level;
    (void)maxMs;
    delayMs(2);
  }

  // Command followed by its parameter bytes.
  void send(uint8_t cmd, std::initializer_list<uint8_t> params) {
    command(cmd);
    if (params.size()) data(params.begin(), params.size());
  }
};

}  // namespace epd
