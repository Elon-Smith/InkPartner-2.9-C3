#pragma once
// Calendar and stock pages for the 128x296 panels (coordinates as in
// epd/canvas.h: x = row from the top, y = column from the left). Each leaves
// the battery corner (rows 0..11, columns 266..295) white for drawBatteryIcon.
#include <cstdint>
#include <vector>

#include "calendar/cn_calendar.h"
#include "epd/canvas.h"
#include "stock/stock.h"

namespace ui {

// Month grid (Monday first, today inverted, a dot under festival and solar
// term days) with today's large date, weekday, lunar date, next solar term
// and the nearest festival countdown.
void drawCalendar(epd::Canvas& canvas, const cal::Date& today);

// One quote with its intraday line against the previous close.
// `now` (Unix) only labels the market state.
void drawStockChart(epd::Canvas& canvas, const stock::Quote& quote, const stock::Series& series, uint32_t now);

// Up to five quotes: name, price, change box (inverted when up) and sparkline.
void drawStockList(epd::Canvas& canvas, const std::vector<stock::Quote>& quotes,
                   const std::vector<stock::Series>& series, uint32_t now);

void drawStockFailed(epd::Canvas& canvas);

}  // namespace ui
