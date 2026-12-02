#pragma once
#include "epd/canvas.h"

namespace ui {
// Fixed built-in glyphs: these screens remain readable when LittleFS fails.
void drawSleeping(epd::Canvas& canvas);
void drawReconnecting(epd::Canvas& canvas, bool savedConfig = false);
void drawConnectedWeatherFailed(epd::Canvas& canvas);
// The cell is too low for the radio or a refresh: charge, then press the key.
void drawLowBattery(epd::Canvas& canvas);
// The resource filesystem cannot be mounted (fonts, settings): reflash it.
void drawStorageFault(epd::Canvas& canvas);
}  // namespace ui
