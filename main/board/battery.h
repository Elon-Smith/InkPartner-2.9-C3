#pragma once
// Cell voltage through the board's 2:1 divider on an ADC1 pin.
//
// The divider (R12/R15, 300 kΩ each) hangs on the cell, ahead of the DC-DC; a
// healthy board shows about 2 V at the pin. A pin above the ADC range (e.g. an
// open R15) reads as clipped, see docs/HARDWARE.md.
//
// USB power is not detected: Board1 has no VBUS or charger-status signal, and
// the CH343 UART line stays high on battery too (measured on two boards). On
// USB the reading is the charger's voltage.
#include <cstdint>

namespace battery {

struct Reading {
  bool valid = false;       // cell voltage inside kMinValidMv..kMaxValidMv
  uint16_t millivolts = 0;  // cell voltage (0 when the ADC failed or clipped)
  bool clipped = false;     // pin above the ADC range (e.g. open lower resistor)
};

// Production/bench verdict for the divider: ok, clipped, range or error.
inline const char* verdict(const Reading& r) {
  return r.valid ? "ok" : r.clipped ? "clipped" : r.millivolts ? "range" : "error";
}

// About 40 ms, no radio needed. Take it before Wi-Fi starts: the radio's load
// would lower the cell reading.
Reading sample();

}  // namespace battery
