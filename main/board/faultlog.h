#pragma once
// Fault counters that outlive power loss (NVS, own namespace), so a fault can
// be read later over USB without a cable having been attached when it
// happened. Written only when a fault is recorded - never in normal
// operation - and NVS is never erased.
#include <cstdint>

#include "board/health.h"

namespace faultlog {

// Adds one to the fault's counter and remembers it as the latest, with the
// (possibly untrusted) clock and the battery voltage of that moment (0: none).
void record(health::Fault fault, uint32_t epoch, uint16_t millivolts);
// Cold boot: one machine-readable line, `IP29_DIAG/1 faults=0` when clean.
void print();
// Fault-injection builds: true the first time `kind` is asked for (stored).
bool injectOnce(uint8_t kind);

}  // namespace faultlog
