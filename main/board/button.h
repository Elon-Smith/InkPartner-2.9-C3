#pragma once
#include "board/button_logic.h"
#include "net/cancel.h"

namespace button {
void begin(bool gpioPress, const Retained& saved);
void setContext(Context context);
Event peek();
Event take();
Event settle();  // resolve a press in progress, at most three seconds
// With several pages a short press during an update is counted instead of
// merged into it (one page each). Off by default: with a single page a press
// during an update stays merged, as before.
void setQueueShorts(bool enabled);
// Short presses counted beyond the event settle()/take() returned; clears them.
uint8_t takeQueued();
operation::Cancel cancellation();
// Freeze sampling and transfer a pending event across the sleep transition.
void prepareSleep(Retained& saved);
}  // namespace button
