#pragma once
// Records the panel byte stream (command + parameter bytes) on a simulated
// clock. BUSY is scriptable per test.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "epd/bus.h"

struct Transfer {
  uint8_t command;
  std::vector<uint8_t> data;
  uint32_t at;
};

class MockBus : public epd::Bus {
public:
  std::vector<Transfer> trace;
  uint32_t clock = 0;
  bool busy = true;                        // level returned when no script is set
  std::function<bool(uint32_t)> busyScript;  // optional: level by time
  int resets = 0;

  void command(uint8_t cmd) override { trace.push_back({cmd, {}, clock}); }
  void data(const uint8_t* bytes, size_t count) override {
    if (trace.empty()) return;
    trace.back().data.insert(trace.back().data.end(), bytes, bytes + count);
  }
  void repeat(uint8_t value, size_t count) override {
    if (!trace.empty()) trace.back().data.insert(trace.back().data.end(), count, value);
  }
  void setReset(bool high) override {
    if (!high) ++resets;
  }
  bool busyHigh() override { return busyScript ? busyScript(clock) : busy; }
  void delayMs(uint32_t ms) override { clock += ms ? ms : 1; }
  uint32_t millis() override { return clock; }

  const Transfer* find(uint8_t cmd) const {
    for (const auto& t : trace)
      if (t.command == cmd) return &t;
    return nullptr;
  }
  // Same text format as tests/golden/trace-*.txt.
  std::string dump() const {
    std::string out;
    char hex[4];
    for (const auto& t : trace) {
      snprintf(hex, sizeof(hex), "%02x", t.command);
      out += std::string("C ") + hex;
      for (uint8_t b : t.data) {
        snprintf(hex, sizeof(hex), "%02x", b);
        out += std::string(" ") + hex;
      }
      out += "\n";
    }
    return out;
  }
};
