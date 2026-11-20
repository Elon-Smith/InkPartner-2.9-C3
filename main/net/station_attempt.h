#pragma once
#include <cstdint>
#include <string>
#include "net/connection_result.h"
#include "net/cancel.h"
struct WifiHint;
namespace wifi {
// Driver already initialized by wifi.cpp. Preserves an active setup AP.
// deadlineMs covers the whole connect operation, including initialization.
ConnectResult stationAttempt(const std::string& ssid, const std::string& password,
                             const WifiHint& hint, bool portalActive, bool& started,
                             uint32_t deadlineMs, operation::Cancel cancel = {});
}
