#pragma once
#include "epd/canvas.h"

namespace ui {
// Fixed built-in glyphs: these screens remain readable when LittleFS fails.
void drawSleeping(epd::Canvas& canvas);
void drawReconnecting(epd::Canvas& canvas, bool savedConfig = false);
void drawConnectedWeatherFailed(epd::Canvas& canvas);
}  // namespace ui
