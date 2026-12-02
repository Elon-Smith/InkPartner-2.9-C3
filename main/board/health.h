#pragma once
// What has to survive a crash, a watchdog reset or a brownout, so the next
// boot can clean up before doing anything else. Kept in RTC no-init memory
// with a checksum: it outlives every reset except loss of power.
//
//  - the panel was still being driven when the wake ended (it must be reset
//    and powered off before any sleep),
//  - a fault raised outside the main task that the next boot has to handle,
//  - consecutive brownout resets and the low-battery stop.
#include <cstdint>

namespace health {

enum class Fault : uint8_t {
  None, WakeTimeout, Panic, Watchdog, Brownout, PanelTimeout, Filesystem, LowBattery, Count
};
const char* name(Fault fault);

// Validates the record. Power-on, or a record that does not check out,
// starts a clean one.
void begin(bool powerOn);

// Around every panel session: set before the first command, cleared once the
// controller has been powered off.
void panelBusy(uint8_t model);
void panelIdle();
// True when an earlier wake ended without powering the panel off.
bool panelLeftActive(uint8_t& model);

// One self-checking word, safe to write from any task (the wake watchdog).
void setPending(Fault fault);
Fault takePending();

uint8_t noteBrownout();  // consecutive brownout resets so far, this one included
void clearBrownouts();   // a wake finished its radio/refresh work normally

bool lowBattery();
void setLowBattery(bool on);

}  // namespace health
