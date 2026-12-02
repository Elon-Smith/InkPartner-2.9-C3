#pragma once
// Reset/wake classification, the configuration button, deep sleep with the
// EPD control lines held, and a wake watchdog that bounds every active period.
#include <cstdint>

namespace power {

// Brownout: the supply sagged below the detector (weak cell under the
// radio's load). Unlike PowerOn it must not go straight back to the radio.
enum class Wake { PowerOn, DeepSleep, Abnormal, Brownout };

void begin();  // release pin holds from the previous sleep, idle EPD lines
Wake wakeReason();
enum class WakeSource { None, Timer, Button, Other };
WakeSource wakeSource();
bool buttonWake();
bool timerWake();
int64_t clockUs();
const char* resetReasonName();
bool resetWasWatchdog();  // an Abnormal reset caused by a hardware watchdog

// Bounds the wake. If it is still running after `ms`, the timer task leaves
// health::Fault::WakeTimeout for the next boot and sleeps for one second,
// without touching SPI or Wi-Fi (the main task may be inside either). That
// boot powers the panel off on the main task and takes the long fault sleep.
// The chip's RTC watchdog (board/backstop.h) is armed later as well (15 s
// plus 1/16 of `ms`), in case the timer task itself is stuck.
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
