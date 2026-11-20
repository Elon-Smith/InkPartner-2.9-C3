#pragma once
#include <cstdint>

namespace bitmaps {

extern const uint8_t kCity[24];     // 12x12 location pin
extern const uint8_t kAir[24];      // 12x12 "AQI"
extern const uint8_t kMessage[24];  // 12x12 speaker
// 35x72 seven-segment digits 0-9; index 10 is the colon.
extern const uint8_t kClockDigits[11][315];

}  // namespace bitmaps
