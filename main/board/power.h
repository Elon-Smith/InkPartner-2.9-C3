#pragma once
// Reset/wake classification, the configuration button, deep sleep with the
// EPD control lines held, and a wake watchdog that bounds every active period.
#include <cstdint>

namespace power {

enum class Wake { PowerOn, DeepSleep, Abnormal };

void begin();  // release pin holds from the previous sleep, idle EPD lines
Wake wakeReason();
enum class WakeSource { None, Timer, Button, Other };
WakeSource wakeSource();
bool buttonWake();
bool timerWake();
int64_t clockUs();
const char* resetReasonName();

// If the wake is still running after `ms`, park the panel lines and sleep for
// an hour (weather forced on the next wake).
void armWatchdog(uint32_t ms, void (*onTimeout)() = nullptr);

// MCU light sleep for at most `ms` while the EPD refreshes (radio must be off).
// CS/DC/RST/SCLK/MOSI stay driven at their current levels. With `wakePin`
// >= 0, also wakes as soon as that input reads `wakeHigh`. Returns false when
// it did not sleep (wake source already active, interval too short, API
// error); the caller then waits normally. An API error disables it until
// the next boot.
bool lightSleep(uint32_t ms, int wakePin = -1, bool wakeHigh = true);

// Saves RetainedState, holds CS/DC/RST/SCLK/MOSI and deep sleeps.
[[noreturn]] void deepSleep(uint32_t seconds);
[[noreturn]] void deepSleepUntil(int64_t deadlineUs);
// No timer except an immediate internal handoff of a pending button event.
[[noreturn]] void deepSleepButton();
// Factory shipping only: GPIO0 wake, no timer or pending-button replay.
[[noreturn]] void deepSleepShipping();

}  // namespace power
