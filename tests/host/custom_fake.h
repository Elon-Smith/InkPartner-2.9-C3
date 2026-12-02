#pragma once
// Controllable custom-page registry for the app_main tests (kit/runtime.h).
#include <cstdint>
#include <string>
#include <vector>

#include "kit/runtime.h"

namespace customfake {
extern size_t count;                 // compiled custom pages: ids 0x40..
extern kit::Placement placement;
extern uint32_t faulted;
extern std::string footer;           // weatherFooter() result
extern const char* fault;            // checkGuard() result
extern std::vector<uint8_t> rendered;
extern uint32_t nextRefresh;         // pageNextRefresh() result (0: now + 86400)
void reset();
}
