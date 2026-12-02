#pragma once
// The phone-set pages (countdown, anniversary, personal card, daily quote),
// drawn with the page kit. Used by the device and by the setup page preview,
// so what the phone shows is exactly what the screen will show.
#include <cstdint>

#include "config/app_config.h"

namespace epd { class Canvas; }

namespace ui {

// Clears the canvas and draws `page` (Page::Countdown .. Page::Quote) for
// local time `now`. `photo`: 128 x 128 1-bpp picture (row-major, MSB first,
// 1 = black) for the anniversary, or nullptr. False for any other page.
// Leaves the battery corner white; kit::diag() reports cut text and missing
// characters.
bool drawFeaturePage(epd::Canvas& canvas, uint8_t page, const AppConfig& config, uint32_t now,
                     const uint8_t* photo);

// Built-in daily poems, and today's index (no repeat within kQuoteCount days).
struct Poem {
  const char* line1;
  const char* line2;
  const char* source;
};
extern const Poem kPoems[];
extern const unsigned kPoemCount;
unsigned poemIndex(int dayNumber);

}  // namespace ui
