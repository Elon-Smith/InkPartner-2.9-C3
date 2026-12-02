#pragma once
// Where the custom pages go in the short-press rotation:
//   kit::Placement::After  - after the pages chosen in the phone setup page
//   kit::Placement::Before - before them (the first custom page shows after a restart)
//   kit::Placement::Only   - only the custom pages (setup page choices are not shown)
#include "kit/runtime.h"

inline constexpr kit::Placement kCustomPlacement = kit::Placement::After;
