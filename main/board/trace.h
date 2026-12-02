#pragma once
// Optional one-line summary of every wake (Kconfig WEATHER_WAKE_TRACE, off by
// default), printed just before deep sleep:
//   IP29_WAKE/1 cause=timer path=clock awake_ms=812 radio_ms=0 conn_ms=0 result=ok mv=0 ...
// At the default log level a minute wake prints nothing at all, so a serial
// record could not tell how long the device was awake or what it did. When
// the option is off every call below compiles to nothing.
#include <cstdint>

#include "sdkconfig.h"

namespace trace {

#if CONFIG_WEATHER_WAKE_TRACE
void cause(const char* name);   // cold / timer / button / abnormal / brownout
void path(const char* name);    // clock / weather / local / stock / portal / fault / lowbat (last one wins)
void result(const char* name);  // ok / wifi / fetch / cached / ... (last one wins)
void radioOn();
void radioOff();
void connected();               // the station has an address
void millivolts(uint16_t mv);
void emit(int64_t sleepUs);     // from the deep-sleep exit
#else
inline void cause(const char*) {}
inline void path(const char*) {}
inline void result(const char*) {}
inline void radioOn() {}
inline void radioOff() {}
inline void connected() {}
inline void millivolts(uint16_t) {}
inline void emit(int64_t) {}
#endif

}  // namespace trace
