#pragma once
// ESP-IDF implementation of epd::Bus: SPI2 master (write-only, mode 0, MSB
// first) with software CS and DC, plus RST/BUSY GPIOs.
#include "epd/bus.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"

namespace epd {

struct SpiPins {
  gpio_num_t sclk, mosi, cs, dc, rst, busy;
};

class SpiBus final : public Bus {
public:
  explicit SpiBus(const SpiPins& pins) : pins_(pins) {}

  // Starts the SPI bus at `clockHz`. Idempotent.
  esp_err_t begin(int clockHz);
  // Releases SPI and parks the lines: CS/DC high, SCLK/MOSI low, RST unchanged.
  void end();

  void command(uint8_t cmd) override;
  void data(const uint8_t* bytes, size_t count) override;
  void repeat(uint8_t value, size_t count) override;
  void setReset(bool high) override;
  bool busyHigh() override;
  void delayMs(uint32_t ms) override;
  uint32_t millis() override;
  void waitBusy(bool level, uint32_t maxMs) override;

  // Optional low-power wait (MCU light sleep), used for BUSY waits and for
  // fixed delays of at least kIdleMinMs. It sleeps at most `maxMs`, may wake
  // early once `wakePin` (>= 0) reads `wakeHigh`, and returns false when it
  // did not sleep; the bus then waits as before. nullptr: original waits.
  using IdleHook = bool (*)(uint32_t maxMs, int wakePin, bool wakeHigh);
  static constexpr uint32_t kIdleMinMs = 10;
  void setIdleHook(IdleHook hook) { idle_ = hook; }

private:
  void write(const uint8_t* bytes, size_t count);

  SpiPins pins_;
  spi_device_handle_t device_ = nullptr;
  IdleHook idle_ = nullptr;
};

}  // namespace epd
