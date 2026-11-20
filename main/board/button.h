#pragma once
#include "board/button_logic.h"
#include "net/cancel.h"

namespace button {
void begin(bool gpioPress, const Retained& saved);
void setContext(Context context);
Event peek();
Event take();
Event settle();  // resolve a press in progress, at most three seconds
operation::Cancel cancellation();
// Freeze sampling and transfer a pending event across the sleep transition.
void prepareSleep(Retained& saved);
}  // namespace button
