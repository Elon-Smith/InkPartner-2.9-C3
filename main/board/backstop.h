#pragma once
// Last line of defence behind the wake watchdog. That watchdog is a software
// timer: if the timer task itself is stuck, nothing would end the wake. The
// chip's RTC watchdog needs no task and resets the whole system instead.
#include <cstdint>

namespace backstop {

void arm(uint32_t ms);  // (re)start; expiry resets the chip (reported as a watchdog reset)
void disarm();          // before every deep sleep

}  // namespace backstop
