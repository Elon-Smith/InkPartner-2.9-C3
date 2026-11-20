#pragma once
// Panel protocols for the two supported 2.9" 128x296 panels. Each panel keeps
// its own reset, BUSY polarity, LUT and power sequence; nothing is shared
// except the Bus seam and the framebuffer format (see canvas.h).
#include <cstdint>

#include "epd/bus.h"
#include "epd/canvas.h"

namespace epd {

// Values match the original configuration indices ("epd_type_index").
enum class Model : uint8_t { Wx29 = 0, Epd2in9d = 10 };

// Guesses the attached panel for screens drawn before a configuration names
// one (setup, factory and fallback pages). Wx29 only on the positive SSD16xx
// signature: BUSY idle low after reset, then a completed BUSY-high pulse for
// its clock/analog enable. Anything else (2.9D, no panel, floating BUSY)
// returns Epd2in9d, the previous fixed choice. Leaves the controller awake;
// the chosen panel's init resets it again.
Model detectModel(Bus& bus);

class Panel {
public:
  explicit Panel(Bus& bus) : bus_(bus) {}
  virtual ~Panel() = default;

  virtual Model model() const = 0;
  virtual void initFull() = 0;
  virtual void initPartial() = 0;
  // Full-frame transfer and refresh; waits for completion.
  virtual void displayFull(const uint8_t* frame) = 0;
  // Differential refresh of a window (inclusive, framebuffer coordinates).
  virtual void displayPartial(int x0, int x1, int y0, int y1, const uint8_t* frame) = 0;
  // Bounded power-off and controller sleep. False on any BUSY fault.
  virtual bool sleep() = 0;

  bool timedOut() const { return busyTimedOut_; }

protected:
  Bus& bus_;
  bool busyTimedOut_ = false;
};

// HINK-E029A01 (SSD16xx-style). BUSY high = busy. Controller RAM survives its
// deep sleep, so minute updates send only the clock window.
class Wx29Panel final : public Panel {
public:
  using Panel::Panel;
  Model model() const override { return Model::Wx29; }
  void initFull() override;
  void initPartial() override;
  void displayFull(const uint8_t* frame) override;
  void displayPartial(int x0, int x1, int y0, int y1, const uint8_t* frame) override;
  bool sleep() override;

private:
  bool waitReady(uint32_t timeoutMs, bool ignorePreviousTimeout = false);
  void writeTable(const uint8_t* table, size_t length);  // waits, then cmd + params
  void reset();
  void setRamArea(uint8_t x0Byte, uint8_t x1Byte, uint16_t yStart, uint16_t yEnd);
  void setRamPointer(uint8_t xByte, uint16_t y);
  void writeRam(const uint8_t* frame, size_t offset, size_t bytesPerRow, size_t rows);
  void update();

  bool busySeen_ = false;  // BUSY read high since displayFull() cleared it
};

// WFS0290CF19LW / Waveshare EPD_2IN9D (UC8151-style). BUSY low = busy, polled
// with GET_STATUS. Deep sleep clears controller RAM, so the last completed
// frame is kept in RTC memory and restored before every partial refresh.
class Epd2in9dPanel final : public Panel {
public:
  static constexpr uint32_t kFullRefreshEvery = 30;  // maintenance full refresh period
  enum class ClockRefresh { Partial, Full, Recover };
  enum class IdleMode { DeepSleep, PowerOffStandby };
  enum class PartialDrive { Reference, ControllerDefault };

  explicit Epd2in9dPanel(Bus& bus, IdleMode idleMode = IdleMode::DeepSleep)
      : Panel(bus), idleMode_(idleMode) {}
  Model model() const override { return Model::Epd2in9d; }
  void initFull() override { init(false); }
  void initPartial() override { init(true); }
  // Reference keeps the recorded Waveshare voltage overrides. ControllerDefault
  // uses reset power/VCOM settings while retaining the same differential LUT.
  void initPartial(PartialDrive drive) { init(true, drive); }
  void displayFull(const uint8_t* frame) override;
  void displayPartial(int x0, int x1, int y0, int y1, const uint8_t* frame) override;
  bool sleep() override;

  // Retained-frame API for minute clock updates.
  bool hasClockFrame() const;
  // Copies the retained frame into `frame` and says which refresh is due.
  ClockRefresh prepareClockFrame(uint8_t* frame) const;
  // Marks the last completed full frame as a valid clock base.
  bool confirmClockFrame();
  void invalidateCache();

private:
  void init(bool partial, PartialDrive drive = PartialDrive::Reference);
  void transfer(int x0, int x1, int y0, int y1, const uint8_t* frame, bool partial);
  void refresh();
  bool waitReady(uint32_t timeoutMs, bool ignorePreviousTimeout = false);

  IdleMode idleMode_;
  bool initialized_ = false;
  bool partialMode_ = false;
  bool imagePending_ = false;
  bool lastFullCompleted_ = false;
  uint32_t pendingCount_ = 0;
  uint32_t pendingClockReady_ = 0;
};

}  // namespace epd
