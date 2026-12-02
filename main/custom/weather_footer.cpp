// Bottom line of the weather page. Return text (at most two short lines of
// 12 px characters) to show it instead of the news headline, or "" to keep
// the headline. Text that does not fit is ignored and the headline stays.
// Example: return ctx.date.weekday == 1 ? "周一例会 9:30，记得带电脑" : "";
#include "kit/kit.h"

std::string ip29_weather_footer([[maybe_unused]] const kit::Context& ctx) { return ""; }
